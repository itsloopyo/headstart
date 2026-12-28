// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "entities.h"

#include <cstring>
#include <stdexcept>

#include "discovery.h"
#include "interfaces.h"

namespace uht::source {
namespace {

Va Address(const void* p) { return reinterpret_cast<Va>(p); }

Reading Missing(std::string why) { return {std::nullopt, true, std::move(why)}; }
Reading Empty(std::string why) { return {std::nullopt, false, std::move(why)}; }

// The int field at `at` that its receive proxy stores `width` bytes into;
// nothing when the width is not 1, 2 or 4.
std::optional<double> IntAt(const std::uint8_t* at, int width, bool isUnsigned) {
    switch (width) {
        case 1: return isUnsigned ? double(*at) : double(static_cast<std::int8_t>(*at));
        case 2: {
            std::uint16_t v;
            std::memcpy(&v, at, 2);
            return isUnsigned ? double(v) : double(static_cast<std::int16_t>(v));
        }
        case 4: {
            std::uint32_t v;
            std::memcpy(&v, at, 4);
            return isUnsigned ? double(v) : double(static_cast<std::int32_t>(v));
        }
        default: return std::nullopt;
    }
}

}  // namespace

Entities::Entities(const Image& client) : client_(&client) {
    const char* name = nullptr;
    void* dll = Interface(L"client.dll", {"VClient018", "VClient017", "VClient016", "VClient008"}, name);
    const std::vector<Va> methods = client.Methods(*static_cast<const Va*>(dll), 16);
    const int allClasses = FindGetAllClasses(client, methods);
    if (allClasses < 0)
        throw std::runtime_error(std::string(name) + " has no single method among its first " + std::to_string(methods.size()) +
                                 " shaped like GetAllClasses() (a load of the class list head and a plain ret)");
    const auto getAllClasses = reinterpret_cast<const ClientClass*(__thiscall*)(void*)>(methods[static_cast<std::size_t>(allClasses)]);
    classes_ = Classes(client, Address(getAllClasses(dll)));
    known_.insert(classes_.begin(), classes_.end());
    const GetClientClassMethod getClientClass = FindGetClientClass(client);
    if (getClientClass.slot < 0)
        throw std::runtime_error("C_BaseEntity has no single vtable slot among its first four shaped like GetClientClass() "
                                 "(a ClientClass address loaded and a plain ret)");
    if (!known_.count(reinterpret_cast<const ClientClass*>(static_cast<std::uintptr_t>(getClientClass.clientClass))))
        throw std::runtime_error("C_BaseEntity's GetClientClass (IClientNetworkable slot " + std::to_string(getClientClass.slot) +
                                 ") returns " + Hex(getClientClass.clientClass) + ", which is not a ClientClass of GetAllClasses");
    getClientClassSlot_ = getClientClass.slot;

    std::set<Va> handleProxies;
    for (const ClientClass* c : classes_)
        EachProp(*c->table, [&](const RecvProp& p) {
            if (!p.name) return;
            names_.insert(p.name);
            if (std::strcmp(p.name, "m_hActiveWeapon") == 0 && p.type == kInt) handleProxies.insert(Address(p.proxy));
        });
    if (handleProxies.size() != 1)
        throw std::runtime_error("the classes' m_hActiveWeapon have " + std::to_string(handleProxies.size()) +
                                 " receive proxies, not the one handle proxy");
    handleProxy_ = *handleProxies.begin();

    const char* listName = nullptr;
    list_ = Interface(L"client.dll", {"VClientEntityList003", "VClientEntityList002"}, listName);
    const std::vector<Va> list = client.Methods(*static_cast<const Va*>(list_), 9);
    std::string why;
    const EntityListMethods m = FindEntityListMethods(client, list, why);
    if (m.entity < 0) throw std::runtime_error(std::string(listName) + ": " + why);
    const auto at = [&](int slot) { return list[static_cast<std::size_t>(slot)]; };
    networkable_ = reinterpret_cast<ByIndexFn>(at(m.networkable));
    networkableFromHandle_ = reinterpret_cast<ByHandleFn>(at(m.networkableFromHandle));
    entity_ = reinterpret_cast<ByIndexFn>(at(m.entity));
    entityFromHandle_ = reinterpret_cast<ByHandleFn>(at(m.entityFromHandle));
    slots_ = m;
}

Entities::Entity Entities::Of(void* entity, void* networkable) const {
    if (!entity || !networkable) return {};
    // IClientNetworkable: GetIClientUnknown, (Release,) GetClientClass.
    const auto vtable = *static_cast<const Va*>(networkable);
    const auto getClientClass = reinterpret_cast<const ClientClass*(__thiscall*)(void*)>(
        client_->Read<Va>(vtable + sizeof(Va) * static_cast<Va>(getClientClassSlot_)));
    const ClientClass* c = getClientClass(networkable);
    if (!known_.count(c))
        throw std::runtime_error("IClientNetworkable slot " + std::to_string(getClientClassSlot_) + " of the entity at " + Hex(Address(entity)) +
                                 " returned " + Hex(Address(c)) +
                                 ", which is not a ClientClass of GetAllClasses");
    return {static_cast<std::uint8_t*>(entity), c->table};
}

Entities::Entity Entities::ByIndex(int index) const { return Of(entity_(list_, index), networkable_(list_, index)); }

Entities::Entity Entities::ByHandle(std::uint32_t handle) const {
#ifdef _WIN64
    // CBaseHandle has a copy constructor, so MSVC's x64 convention passes it by address.
    return Of(entityFromHandle_(list_, &handle), networkableFromHandle_(list_, &handle));
#else
    return Of(entityFromHandle_(list_, handle), networkableFromHandle_(list_, handle));
#endif
}

const std::optional<FoundProp>& Entities::Find(const RecvTable& table, std::string_view name) {
    auto& inTable = found_[&table];
    if (const auto it = inTable.find(name); it != inTable.end()) return it->second;
    std::string key(name);
    std::optional<FoundProp> prop = FindProp(table, key);
    return inTable.emplace(std::move(key), prop).first->second;
}

const FoundProp& Entities::BaseEntityInt(const char* name) {
    const RecvTable* base = nullptr;
    for (const ClientClass* c : classes_)
        if (std::strcmp(c->table->name, "DT_BaseEntity") == 0) base = c->table;
    if (!base) throw std::runtime_error("no client class receives DT_BaseEntity");
    const std::optional<FoundProp>& f = Find(*base, name);
    if (!f) throw std::runtime_error(std::string("DT_BaseEntity has no ") + name);
    if (f->prop->type != kInt) throw std::runtime_error(std::string("DT_BaseEntity's ") + name + " is not an int");
    return *f;
}

std::uint32_t Entities::BaseEntityShort(const char* name) {
    const FoundProp& f = BaseEntityInt(name);
    const Va proxy = Address(f.prop->proxy);
    if (StoreWidth(*client_, proxy) != 2 && StoreWidthPastCalls(*client_, proxy) != 2)
        throw std::runtime_error(std::string("DT_BaseEntity's ") + name + " is not received 2 bytes wide");
    return f.offset;
}

std::uint32_t Entities::BaseEntityField(const char* name, bool handle) {
    const FoundProp& f = BaseEntityInt(name);
    if (handle) {
        if (Address(f.prop->proxy) != handleProxy_)
            throw std::runtime_error(std::string("DT_BaseEntity's ") + name + " is not received through the entity handle proxy");
        return f.offset;
    }
    const int width = Width(*f.prop);
    if (width != 4)
        throw std::runtime_error(std::string("DT_BaseEntity's ") + name + " is received " + std::to_string(width) + " bytes wide, not 4");
    return f.offset;
}

int Entities::Width(const RecvProp& prop) {
    const Va proxy = Address(prop.proxy);
    if (const auto it = widths_.find(proxy); it != widths_.end()) return it->second;
    return widths_[proxy] = StoreWidth(*client_, proxy);
}

Reading Entities::Read(const Path& path, int localIndex, std::uint8_t** byte) {
    Entity e = ByIndex(localIndex);
    if (!e.base) return Empty("there is no local player");
    const std::uint8_t* const local = e.base;
    if (path.root == "weapon") {
        const std::optional<FoundProp>& h = Find(*e.table, "m_hActiveWeapon");
        if (!h) return Missing(std::string("the local player's ") + e.table->name + " has no m_hActiveWeapon");
        e = ByHandle(*reinterpret_cast<const std::uint32_t*>(e.base + h->offset));
        if (!e.base) return Empty("the local player holds no weapon");
    }
    std::uint8_t* object = e.base;
    const RecvTable* table = e.table;
    for (std::size_t i = 0; i < path.props.size(); ++i) {
        const std::string& name = path.props[i];
        const bool last = i + 1 == path.props.size();
        const std::optional<FoundProp>& f = Find(*table, name);
        if (!f) return Missing(name + " is not in " + table->name);
        std::uint8_t* at = object + f->offset;
        const RecvProp& p = *f->prop;
        if (p.type == kDataTable) {
            if (last) return Empty(name + " is a table, not a value");
            object = at;
            table = p.dataTable;
            continue;
        }
        const bool handle = p.type == kInt && Address(p.proxy) == handleProxy_;
        if (handle) {
            const Entity next = ByHandle(*reinterpret_cast<const std::uint32_t*>(at));
            // The player itself is no other entity: Garry's Mod's camera
            // hands the view back with SetViewEntity(player).
            if (last) return {next.base && next.base != local ? 1.0 : 0.0};
            if (!next.base) return Empty(name + " holds no entity");
            object = next.base;
            table = next.table;
            continue;
        }
        if (!last) return Empty(name + " is neither a table nor a handle, so " + path.props[i + 1] + " cannot be under it");
        if (p.type == kFloat) {
            float v;
            std::memcpy(&v, at, 4);
            return {v};
        }
        if (p.type != kInt) return Empty(name + " is not a number (RecvProp type " + std::to_string(p.type) + ")");
        const int width = Width(p);
        const std::optional<double> value = IntAt(at, width, (p.flags & kUnsignedFlag) != 0);
        if (byte && width == 1) *byte = at;
        if (!value)
            return Empty(name + "'s receive proxy at RVA " + Hex(Address(p.proxy) - client_->Base()) +
                         " does not show how wide the field is");
        return {value};
    }
    throw std::logic_error("path " + path.text + " names no property");
}

}  // namespace uht::source
