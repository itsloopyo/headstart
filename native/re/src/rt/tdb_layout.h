// SPDX-License-Identifier: LicenseRef-Headstart AND MIT
// Copyright (c) 2026 itsloopyo
//
// The RE Engine type database as versions 83 (Resident Evil Requiem), 71
// (Resident Evil 4), 70 (Resident Evil 2, 3 and 7 as Steam ships them now) and
// 69 (Resident Evil Village) lay it out. Taken from REFramework
// (https://github.com/praydog/REFramework, MIT, Copyright (c) 2019 praydog),
// shared/sdk/RETypeDB.hpp and RETypeDefinition.hpp: version 83 at d052e8f, the
// others at f00d6be. The bitfields rely on MSVC's layout, as REFramework's do.

#pragma once

#include <cstddef>
#include <cstdint>

namespace uht::re::rt::tdb83 {

struct Header {
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t numTypes;
    std::uint32_t typesStartOfGenerics;
    std::uint32_t unkTdb74;
    std::uint32_t numMethods;
    std::uint32_t numFields;
    std::uint32_t numTypeImpl;
    std::uint32_t numFieldImpl;
    std::uint32_t numMethodImpl;
    std::uint32_t numPropertyImpl;
    std::uint32_t numProperties;
    std::uint32_t numEvents;
    std::uint32_t numParams;
    std::uint32_t numAttributes;
    std::int32_t numInitData;
    std::uint32_t numAttributes2;
    std::uint32_t numInternStrings;
    std::uint32_t unkTdb82;
    std::uint32_t numModules;
    std::int32_t devEntry;
    std::int32_t appEntry;
    std::uint32_t numStringPool;
    std::uint32_t numBytePool;
    void* modules;
    struct TypeDef* types;
    struct TypeImpl* typesImpl;
    struct MethodDef* methods;
    struct MethodImpl* methodsImpl;
    struct FieldDef* fields;
    struct FieldImpl* fieldsImpl;
    void* properties;
    void* propertiesImpl;
    void* events;
    void* params;
    void* attributes;
    void* initData;
    void* unk;
    void* attributes2;
    const char* stringPool;
    const std::uint8_t* bytePool;
    void* internStrings;
};
static_assert(offsetof(Header, types) == 0x68);
static_assert(offsetof(Header, stringPool) == 0xD8);

struct TypeDef {
    std::uint64_t index : 19;
    std::uint64_t parent : 19;
    std::uint64_t declaring : 19;
    std::uint64_t underlying : 7;
    std::uint64_t array : 19;
    std::uint64_t element : 19;
    std::uint64_t implIndex : 18;
    std::uint64_t system : 7;
    std::uint32_t typeFlags;
    std::uint32_t size;
    std::uint32_t fqnHash;
    std::uint32_t typeCrc;
    std::uint64_t defaultCtor : 22;
    std::uint64_t memberMethod : 22;
    std::uint64_t memberField : 20;
    std::uint32_t numMemberProp : 12;
    std::uint32_t memberProp : 19;
    std::uint32_t unkData : 26;
    std::uint32_t objectType : 3;
    std::int64_t unkBeforeGenerics : 26;
    std::int64_t generics : 26;
    std::int64_t interfaces : 12;
    void* type;  // the native REType
    void* managedVt;
    std::uint64_t unkTdb74;
};
static_assert(sizeof(TypeDef) == 0x50);
static_assert(offsetof(TypeDef, type) == 0x38);
static_assert(offsetof(TypeDef, typeFlags) == 0x10);

#pragma pack(push, 4)
struct TypeImpl {
    std::int64_t nameOffset : 28;
    std::int64_t namespaceOffset : 28;
    std::int32_t fieldSize;
    std::int32_t staticFieldSize;
    std::uint64_t pad0 : 33;
    std::uint64_t numMemberFields : 24;
    std::uint64_t pad1 : 7;
    std::uint16_t numMemberMethods;
    std::int16_t numNativeVtable;
    std::int16_t interfaceId;
    char pad1e[0x12];
};
static_assert(sizeof(TypeImpl) == 0x30);
static_assert(offsetof(TypeImpl, numMemberMethods) == 0x18);

struct MethodDef {
    std::uint32_t declaring : 19;
    std::uint32_t paramsLo : 13;
    std::uint32_t implId : 19;
    std::uint32_t paramsHi : 13;
    std::int32_t encodedOffset;
};
static_assert(sizeof(MethodDef) == 0xC);

struct MethodImpl {
    std::uint16_t attributesId;
    std::int16_t vtableIndex;
    std::uint16_t flags;
    std::uint16_t implFlags;
    std::uint32_t nameOffset;
};

struct ParamDef {
    std::uint16_t attributesId;
    std::uint16_t initDataIndex;
    std::uint32_t nameOffset : 30;
    std::uint32_t modifier : 2;
    std::uint32_t typeId : 19;
    std::uint32_t flags : 13;
};
#pragma pack(pop)

struct FieldDef {
    std::uint64_t declaring : 19;
    std::uint64_t implId : 19;
    std::uint64_t fieldType : 19;
    std::uint64_t initDataHi : 6;
    std::uint64_t rest : 1;
};
static_assert(sizeof(FieldDef) == 8);

struct FieldImpl {
    std::uint16_t attributesId;
    std::uint16_t unk : 1;
    std::uint16_t flags : 15;
    std::uint32_t offset : 26;
    std::uint32_t initDataLo : 6;
    std::uint32_t nameOffset : 28;
    std::uint32_t initDataMid : 4;
};

}  // namespace uht::re::rt::tdb83

namespace uht::re::rt {

// The parameter list a method's params offset points at in the byte pool, the
// same in every version here.
struct ParamList {
    std::uint16_t numParams;
    std::uint16_t invokeId;
    std::uint32_t returnType;
    std::uint32_t params[1];
};

}  // namespace uht::re::rt

// Version 71 (Resident Evil 4). Methods, parameters and fields are laid out as
// in 83; the header, the type definition and the type implementation differ.
namespace uht::re::rt::tdb71 {

struct TypeDef;
struct TypeImpl;

struct Header {
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t initialized;
    std::uint32_t numTypes;
    std::uint32_t numMethods;
    std::uint32_t numFields;
    std::uint32_t numTypeImpl;
    std::uint32_t numFieldImpl;
    std::uint32_t numMethodImpl;
    std::uint32_t numPropertyImpl;
    std::uint32_t numProperties;
    std::uint32_t numEvents;
    std::uint32_t numParams;
    std::uint32_t numAttributes;
    std::int32_t numInitData;
    std::uint32_t numAttributes2;
    std::uint32_t numInternStrings;
    std::uint32_t numModules;
    std::int32_t devEntry;
    std::int32_t appEntry;
    std::uint32_t numStringPool;
    std::uint32_t numBytePool;
    void* modules;
    TypeDef* types;
    TypeImpl* typesImpl;
    tdb83::MethodDef* methods;
    tdb83::MethodImpl* methodsImpl;
    tdb83::FieldDef* fields;
    tdb83::FieldImpl* fieldsImpl;
    void* properties;
    void* propertiesImpl;
    void* events;
    void* params;
    void* attributes;
    void* initData;
    void* unk;
    void* attributes2;
    const char* stringPool;
    const std::uint8_t* bytePool;
    void* internStrings;
};
static_assert(offsetof(Header, types) == 0x60);
static_assert(offsetof(Header, params) == 0xA8);
static_assert(offsetof(Header, stringPool) == 0xD0);

struct TypeDef {
    std::uint64_t index : 19;
    std::uint64_t parent : 19;
    std::uint64_t declaring : 19;
    std::uint64_t underlying : 7;
    std::uint64_t array : 19;
    std::uint64_t element : 19;
    std::uint64_t implIndex : 18;
    std::uint64_t system : 7;
    std::uint32_t typeFlags;
    std::uint32_t size;
    std::uint32_t fqnHash;
    std::uint32_t typeCrc;
    std::uint64_t defaultCtor : 22;
    std::uint64_t memberMethod : 22;
    std::uint64_t memberField : 19;
    std::uint32_t numMemberProp : 12;
    std::uint32_t memberProp : 19;
    std::uint32_t unkData : 26;
    std::uint32_t objectType : 3;
    std::int64_t unkBeforeGenerics : 26;
    std::int64_t generics : 26;
    std::int64_t interfaces : 12;
    void* type;  // the native REType
    void* managedVt;
};
static_assert(sizeof(TypeDef) == 0x48);
static_assert(offsetof(TypeDef, typeCrc) == 0x1C);
static_assert(offsetof(TypeDef, typeFlags) == 0x10);

#pragma pack(push, 4)
struct TypeImpl {
    std::int32_t nameOffset;
    std::int32_t namespaceOffset;
    std::int32_t fieldSize;
    std::int32_t staticFieldSize;
    std::uint64_t pad0 : 33;
    std::uint64_t numMemberFields : 24;
    std::uint64_t pad1 : 7;
    std::uint16_t numMemberMethods;
    std::int16_t numNativeVtable;
    std::int16_t interfaceId;
    char pad1e[0x12];
};
#pragma pack(pop)
static_assert(sizeof(TypeImpl) == 0x30);
static_assert(offsetof(TypeImpl, numMemberMethods) == 0x18);

}  // namespace uht::re::rt::tdb71

// Versions 69 (Resident Evil Village) and 70 (Resident Evil 2, 3 and 7): type
// indices are 18 bits, a method holds its code's address, and a field keeps its
// offset on the definition and its type on the implementation.
namespace uht::re::rt::tdb69 {

struct TypeDef;
struct TypeImpl;
struct MethodDef;
struct FieldDef;
struct FieldImpl;

// Version 69's header. Version 70's has one more pointer before attributes2
// (Header70).
struct Header {
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t initialized;
    std::uint32_t numTypes;
    std::uint32_t numMethods;
    std::uint32_t numFields;
    std::uint32_t numTypeImpl;
    std::uint32_t numFieldImpl;
    std::uint32_t numMethodImpl;
    std::uint32_t numPropertyImpl;
    std::uint32_t numProperties;
    std::uint32_t numEvents;
    std::uint32_t numParams;
    std::uint32_t numAttributes;
    std::int32_t numInitData;
    std::uint32_t numAttributes2;
    std::uint32_t numInternStrings;
    std::uint32_t numModules;
    std::int32_t devEntry;
    std::int32_t appEntry;
    std::uint32_t numStringPool;
    std::uint32_t numBytePool;
    void* modules;
    TypeDef* types;
    TypeImpl* typesImpl;
    MethodDef* methods;
    tdb83::MethodImpl* methodsImpl;
    FieldDef* fields;
    FieldImpl* fieldsImpl;
    void* properties;
    void* propertiesImpl;
    void* events;
    void* params;
    void* attributes;
    void* initData;
    void* attributes2;
    const char* stringPool;
    const std::uint8_t* bytePool;
    void* internStrings;
};
static_assert(offsetof(Header, types) == 0x60);
static_assert(offsetof(Header, params) == 0xA8);
static_assert(offsetof(Header, stringPool) == 0xC8);

struct Header70 {
    std::uint32_t magic;
    std::uint32_t version;
    std::uint32_t initialized;
    std::uint32_t numTypes;
    std::uint32_t numMethods;
    std::uint32_t numFields;
    std::uint32_t numTypeImpl;
    std::uint32_t numFieldImpl;
    std::uint32_t numMethodImpl;
    std::uint32_t numPropertyImpl;
    std::uint32_t numProperties;
    std::uint32_t numEvents;
    std::uint32_t numParams;
    std::uint32_t numAttributes;
    std::int32_t numInitData;
    std::uint32_t numAttributes2;
    std::uint32_t numInternStrings;
    std::uint32_t numModules;
    std::int32_t devEntry;
    std::int32_t appEntry;
    std::uint32_t numStringPool;
    std::uint32_t numBytePool;
    void* modules;
    TypeDef* types;
    TypeImpl* typesImpl;
    MethodDef* methods;
    tdb83::MethodImpl* methodsImpl;
    FieldDef* fields;
    FieldImpl* fieldsImpl;
    void* properties;
    void* propertiesImpl;
    void* events;
    void* params;
    void* attributes;
    void* initData;
    void* unk;
    void* attributes2;
    const char* stringPool;
    const std::uint8_t* bytePool;
    void* internStrings;
};
static_assert(offsetof(Header70, stringPool) == 0xD0);

struct TypeDef {
    std::uint64_t index : 18;
    std::uint64_t parent : 18;
    std::uint64_t declaring : 18;
    std::uint64_t underlying : 7;
    std::uint64_t objectType : 3;
    std::uint64_t array : 18;
    std::uint64_t element : 18;
    std::uint64_t implIndex : 18;
    std::uint64_t system : 10;
    std::uint32_t typeFlags;
    std::uint32_t size;
    std::uint32_t fqnHash;
    std::uint32_t typeCrc;
    std::uint32_t defaultCtor;
    std::uint32_t vt;
    std::uint32_t memberMethod;
    std::uint32_t memberField;
    std::uint32_t numMemberProp : 12;
    std::uint32_t memberProp : 18;
    std::uint32_t memberEvent;
    std::int32_t interfaces;
    std::int32_t generics;
    void* type;  // the native REType
    void* managedVt;
};
static_assert(sizeof(TypeDef) == 0x50);
static_assert(offsetof(TypeDef, type) == 0x40);
static_assert(offsetof(TypeDef, typeFlags) == 0x10);

#pragma pack(push, 4)
struct TypeImpl {
    std::int32_t nameOffset;
    std::int32_t namespaceOffset;
    std::int32_t fieldSize;
    std::int32_t staticFieldSize;
    std::uint8_t moduleId;
    std::uint8_t arrayRank;
    std::uint16_t numMemberMethods;
    std::int32_t numMemberFields;
    std::int16_t interfaceId;
    std::uint16_t numNativeVtable;
    std::uint16_t attributesId;
    std::uint16_t numVtable;
    std::uint64_t mark;
    std::uint64_t cycle;
};

struct ParamDef {
    std::uint16_t attributesId;
    std::uint16_t initDataIndex;
    std::uint32_t nameOffset : 30;
    std::uint32_t modifier : 2;
    std::uint32_t typeId : 18;
    std::uint32_t flags : 14;
};
#pragma pack(pop)
static_assert(offsetof(TypeImpl, numMemberMethods) == 0x12);
static_assert(offsetof(TypeImpl, numMemberFields) == 0x14);

struct MethodDef {
    std::uint64_t declaring : 18;
    std::uint64_t implId : 20;
    std::uint64_t params : 26;
    void* function;
};
static_assert(sizeof(MethodDef) == 0x10);

struct FieldDef {
    std::uint64_t declaring : 18;
    std::uint64_t implId : 20;
    std::uint64_t offset : 26;
};
static_assert(sizeof(FieldDef) == 8);

struct FieldImpl {
    std::uint16_t attributesId;
    std::uint16_t flags;
    std::uint32_t fieldType : 18;
    std::uint32_t initDataLo : 14;
    std::uint32_t nameOffset : 30;
    std::uint32_t initDataHi : 2;
};
static_assert(sizeof(FieldImpl) == 0xC);

}  // namespace uht::re::rt::tdb69
