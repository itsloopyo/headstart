// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "image.h"

// The client's networked properties: every entity class client.dll knows is a
// ClientClass in the list IBaseClientDLL::GetAllClasses hands out, and each
// names the RecvTable its networked fields are received into. A property's
// offset is from the start of the entity (C_BaseEntity), or of the struct a
// nested table (m_Local, baseclass) is received into.
namespace uht::source {

// dt_recv.h's layouts, the same in the 2013 branch and Portal 2's, with
// pointers as wide as the build's.
struct RecvTable;
struct RecvProp {
    const char* name;
    int type;
    int flags;
    int stringBufferSize;
    bool insideArray;
    const void* extraData;
    const RecvProp* arrayProp;
    void* arrayLengthProxy;
    void* proxy;
    void* dataTableProxy;
    const RecvTable* dataTable;
    int offset;
    int elementStride;
    int elements;
    const char* parentArrayPropName;
};
#ifdef _WIN64
static_assert(sizeof(RecvProp) == 0x60);
#else
static_assert(sizeof(RecvProp) == 0x3C);
#endif

struct RecvTable {
    const RecvProp* props;
    int count;
    void* decoder;
    const char* name;
    bool initialized;
    bool inMainList;
};

struct ClientClass {
    void* create;
    void* createEvent;
    const char* name;
    const RecvTable* table;
    const ClientClass* next;
    int id;
};

// SendPropType: DPT_Int, DPT_Float, DPT_Vector, DPT_VectorXY, DPT_String, DPT_Array, DPT_DataTable.
enum PropType : int { kInt = 0, kFloat = 1, kDataTable = 6 };
inline constexpr int kUnsignedFlag = 1;  // SPROP_UNSIGNED

// Every class in the list starting at `head`. Throws when a node or its table
// is not in `client` or does not look like a ClientClass naming a DT_ table.
std::vector<const ClientClass*> Classes(const Image& client, Va head);

struct FoundProp {
    const RecvProp* prop;
    std::uint32_t offset;  // from the start of the object `table` is received into
};

// The property `name` in `table` or any table nested in it. Nothing when none
// has it; throws when it is found at two different offsets, which only naming
// the table it is in can settle.
std::optional<FoundProp> FindProp(const RecvTable& table, const std::string& name);

// Calls `visit` on every property of `table` and the tables nested in it.
template <class Visit>
void EachProp(const RecvTable& table, const Visit& visit) {
    for (int i = 0; i < table.count; ++i) {
        const RecvProp& p = table.props[i];
        visit(p);
        if (p.type == kDataTable && p.dataTable) EachProp(*p.dataTable, visit);
    }
}

// How many bytes an int receive proxy (RecvProxy_Int32ToInt8, 16 or 32, or a
// game's own) stores into the field: 1, 2 or 4. A proxy that first hands its
// own three arguments (pData, pStruct, pOut, from its frame) to another proxy
// that calls nothing stores what that one does (Left 4 Dead 2's
// m_iObserverMode: RecvProxy_Int32ToInt32, then work of its own). In the
// x64 build the arguments come in rcx, rdx and r8, and a forward is a direct
// call before which none of them has been changed. 0 when it
// otherwise calls out or stores more than one width, which leaves the field's
// size unknown. A proxy behind an incremental link's thunk (The Stanley
// Parable) is read where the thunk leads.
int StoreWidth(const Image& image, Va proxy);

// The same of a proxy that asks the game something on its way (Portal's m_nModelIndex: which protocol a demo was recorded
// with), as long as pOut is not handed on and each store is through it. 0 where it is not such a one, and in the x64 build.
int StoreWidthPastCalls(const Image& image, Va proxy);

}  // namespace uht::source
