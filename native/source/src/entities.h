// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "image.h"
#include "netvars.h"
#include "profile.h"
#include "shapes.h"

// Profile paths read off the client's entities: IBaseClientDLL::GetAllClasses
// (FindGetAllClasses) for the classes and their RecvTables, IClientEntityList
// (VClientEntityList003) for the entities, and IClientNetworkable's
// GetClientClass (FindGetClientClass) for an entity's class.
namespace uht::source {

class Entities {
public:
    // Throws when either interface is missing or not shaped as expected, or
    // when the classes' m_hActiveWeapon do not share one handle proxy.
    explicit Entities(const Image& client);

    std::size_t ClassCount() const { return classes_.size(); }
    Va HandleProxy() const { return handleProxy_; }
    const EntityListMethods& ListSlots() const { return slots_; }
    // Whether any table of any class has a property named `name`.
    bool Names(const std::string& name) const { return names_.count(name) != 0; }

    // `path` (not an engine one) for the local player at entity index
    // `localIndex`. Game thread only. Throws when the game breaks what these
    // reads rest on (an entity whose class is not in the list) or the path
    // is one no entity can satisfy (a name at two offsets). Where the path ends at an int kept in one byte, `byte` is told
    // where that is.
    Reading Read(const Path& path, int localIndex, std::uint8_t** byte = nullptr);

    // The entity at `index` (IClientEntityList::GetClientEntity), null when
    // there is none. Game thread only.
    void* EntityAt(int index) const { return entity_(list_, index); }

    // Where every entity keeps DT_BaseEntity's `name`, from the start of the
    // entity: an entity handle, or else a 4-byte int. Throws when the client
    // has no DT_BaseEntity, or it has no such property of that kind.
    std::uint32_t BaseEntityField(const char* name, bool handle);
    // The same for one kept in 2 bytes, received by a proxy that may ask the game something first (StoreWidthPastCalls).
    std::uint32_t BaseEntityShort(const char* name);

private:
    const FoundProp& BaseEntityInt(const char* name);
    struct Entity {
        std::uint8_t* base = nullptr;
        const RecvTable* table = nullptr;
    };
    Entity ByIndex(int index) const;
    Entity ByHandle(std::uint32_t handle) const;
    Entity Of(void* entity, void* networkable) const;
    const std::optional<FoundProp>& Find(const RecvTable& table, std::string_view name);
    int Width(const RecvProp& prop);

    const Image* client_;
    std::vector<const ClientClass*> classes_;
    std::set<const ClientClass*> known_;
    std::set<std::string> names_;
    Va handleProxy_ = 0;
    int getClientClassSlot_ = 0;
    void* list_ = nullptr;
    using ByIndexFn = void*(__thiscall*)(void*, int);
#ifdef _WIN64
    // CBaseHandle is a class, so the x64 convention passes it by address.
    using ByHandleFn = void*(__thiscall*)(void*, const std::uint32_t*);
#else
    using ByHandleFn = void*(__thiscall*)(void*, std::uint32_t);
#endif
    ByIndexFn networkable_ = nullptr, entity_ = nullptr;
    ByHandleFn networkableFromHandle_ = nullptr, entityFromHandle_ = nullptr;
    EntityListMethods slots_;
    // Keyed by table, then name, so a lookup by a path's name copies nothing.
    std::map<const RecvTable*, std::map<std::string, std::optional<FoundProp>, std::less<>>> found_;
    std::map<Va, int> widths_;
};

}  // namespace uht::source
