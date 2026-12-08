// SPDX-License-Identifier: LicenseRef-Headstart AND MIT
// Copyright (c) 2026 itsloopyo
//
// Where each type database version the layer reads keeps each value, as
// core's Layout. Which field each version keeps where follows REFramework
// (MIT, Copyright (c) 2019 praydog), shared/sdk/RETypeDB.cpp and
// RETypeDefDispatch.hpp at f00d6be.

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

#include <cameraunlock/re_engine/tdb_reader.h>

#include "rt/rt.h"
#include "rt/tdb_layout.h"

namespace uht::re::rt {
namespace {

namespace cu = cameraunlock::re_engine;

#ifdef __clang__
#pragma clang diagnostic ignored "-Wbitfield-constant-conversion"
#endif
// All ones in a member's own type; a bitfield keeps as many as it has bits.
template <class T>
constexpr T Ones() {
    return static_cast<T>(~T{});
}

template <class Header>
cu::Layout::Header HeaderOffsets() {
    cu::Layout::Header h;
    h.typeCount = offsetof(Header, numTypes);
    h.paramCount = offsetof(Header, numParams);
    h.stringBytes = offsetof(Header, numStringPool);
    h.literalCount = offsetof(Header, numInitData);
    h.typeTable = offsetof(Header, types);
    h.typeDetailTable = offsetof(Header, typesImpl);
    h.methodTable = offsetof(Header, methods);
    h.methodDetailTable = offsetof(Header, methodsImpl);
    h.fieldTable = offsetof(Header, fields);
    h.fieldDetailTable = offsetof(Header, fieldsImpl);
    h.paramTable = offsetof(Header, params);
    h.literalTable = offsetof(Header, initData);
    h.strings = offsetof(Header, stringPool);
    h.blob = offsetof(Header, bytePool);
    return h;
}

// Every version here names its type definition and implementation members
// alike; only their widths and places differ. 83's name and namespace offsets
// are signed bitfields.
template <class TypeDef, class TypeImpl>
void TypeBits(cu::Layout& l, bool signedNames) {
    using D = TypeDef;
    using I = TypeImpl;
    l.type.size = sizeof(D);
    l.type.self = cu::BitsOf<D>([](D& s) { s.index = Ones<decltype(s.index)>(); });
    l.type.parent = cu::BitsOf<D>([](D& s) { s.parent = Ones<decltype(s.parent)>(); });
    l.type.enclosing = cu::BitsOf<D>([](D& s) { s.declaring = Ones<decltype(s.declaring)>(); });
    l.type.elementType = cu::BitsOf<D>([](D& s) { s.underlying = Ones<decltype(s.underlying)>(); });
    l.type.kind = cu::BitsOf<D>([](D& s) { s.objectType = Ones<decltype(s.objectType)>(); });
    l.type.instanceSize = cu::BitsOf<D>([](D& s) { s.size = Ones<decltype(s.size)>(); });
    l.type.firstMethod = cu::BitsOf<D>([](D& s) { s.memberMethod = Ones<decltype(s.memberMethod)>(); });
    l.type.firstField = cu::BitsOf<D>([](D& s) { s.memberField = Ones<decltype(s.memberField)>(); });
    l.type.detail = cu::BitsOf<D>([](D& s) { s.implIndex = Ones<decltype(s.implIndex)>(); });
    l.type.attributes = cu::BitsOf<D>([](D& s) { s.typeFlags = Ones<decltype(s.typeFlags)>(); });

    l.typeDetail.size = sizeof(I);
    l.typeDetail.name = cu::BitsOf<I>([](I& s) { s.nameOffset = Ones<decltype(s.nameOffset)>(); }, signedNames);
    l.typeDetail.nameSpace = cu::BitsOf<I>([](I& s) { s.namespaceOffset = Ones<decltype(s.namespaceOffset)>(); }, signedNames);
    l.typeDetail.valueSize = cu::BitsOf<I>([](I& s) { s.fieldSize = Ones<decltype(s.fieldSize)>(); }, true);
    l.typeDetail.fieldCount = cu::BitsOf<I>([](I& s) { s.numMemberFields = Ones<decltype(s.numMemberFields)>(); });
    l.typeDetail.methodCount = cu::BitsOf<I>([](I& s) { s.numMemberMethods = Ones<decltype(s.numMemberMethods)>(); });
}

template <class ParamDef>
void SharedBits(cu::Layout& l) {
    using P = ParamDef;
    l.param.size = sizeof(P);
    l.param.type = cu::BitsOf<P>([](P& s) { s.typeId = Ones<decltype(s.typeId)>(); });

    // Each init data entry is a signed 32-bit offset into the byte pool.
    l.literal.size = sizeof(std::int32_t);
    l.literal.blobOffset = {0, 0, 32, true};

    using S = ParamList;
    l.signature.paramCount = cu::BitsOf<S>([](S& s) { s.numParams = Ones<decltype(s.numParams)>(); });
    l.signature.returns = cu::BitsOf<S>([](S& s) { s.returnType = Ones<decltype(s.returnType)>(); });
    l.signature.firstParam = cu::BitsOf<S>([](S& s) { s.params[0] = Ones<std::uint32_t>(); });
    l.signature.paramStride = sizeof(S::params[0]);
}

// Methods, parameters and fields as versions 83 and 71 lay them out.
template <class Header, class TypeDef, class TypeImpl>
cu::Layout Packed(bool signedNames) {
    cu::Layout l;
    l.header = HeaderOffsets<Header>();
    TypeBits<TypeDef, TypeImpl>(l, signedNames);

    using M = tdb83::MethodDef;
    using MI = tdb83::MethodImpl;
    l.method.size = sizeof(M);
    l.method.detailSize = sizeof(MI);
    l.method.detail = cu::BitsOf<M>([](M& s) { s.implId = Ones<decltype(s.implId)>(); });
    l.method.name = {{cu::Record::Detail, cu::BitsOf<MI>([](MI& s) { s.nameOffset = Ones<decltype(s.nameOffset)>(); })}};
    l.method.attributes = {{cu::Record::Detail, cu::BitsOf<MI>([](MI& s) { s.flags = Ones<decltype(s.flags)>(); })}};
    l.method.signature = {{cu::Record::Main, cu::BitsOf<M>([](M& s) { s.paramsLo = Ones<decltype(s.paramsLo)>(); })},
                          {cu::Record::Main, cu::BitsOf<M>([](M& s) { s.paramsHi = Ones<decltype(s.paramsHi)>(); })}};
    l.method.code = cu::BitsOf<M>([](M& s) { s.encodedOffset = Ones<decltype(s.encodedOffset)>(); }, true);
    l.codeIsAddress = false;

    using F = tdb83::FieldDef;
    using FI = tdb83::FieldImpl;
    l.field.size = sizeof(F);
    l.field.detailSize = sizeof(FI);
    l.field.detail = cu::BitsOf<F>([](F& s) { s.implId = Ones<decltype(s.implId)>(); });
    l.field.name = {{cu::Record::Detail, cu::BitsOf<FI>([](FI& s) { s.nameOffset = Ones<decltype(s.nameOffset)>(); })}};
    l.field.attributes = {{cu::Record::Detail, cu::BitsOf<FI>([](FI& s) { s.flags = Ones<decltype(s.flags)>(); })}};
    l.field.offset = {{cu::Record::Detail, cu::BitsOf<FI>([](FI& s) { s.offset = Ones<decltype(s.offset)>(); })}};
    l.field.type = {{cu::Record::Main, cu::BitsOf<F>([](F& s) { s.fieldType = Ones<decltype(s.fieldType)>(); })}};
    l.field.literal = {{cu::Record::Detail, cu::BitsOf<FI>([](FI& s) { s.initDataLo = Ones<decltype(s.initDataLo)>(); })},
                       {cu::Record::Detail, cu::BitsOf<FI>([](FI& s) { s.initDataMid = Ones<decltype(s.initDataMid)>(); })},
                       {cu::Record::Main, cu::BitsOf<F>([](F& s) { s.initDataHi = Ones<decltype(s.initDataHi)>(); })}};

    SharedBits<tdb83::ParamDef>(l);
    return l;
}

// Versions 69 and 70: 18-bit type indices, the code's address on the method,
// a field's offset on its definition and its type on its implementation.
template <class Header>
cu::Layout Wide() {
    cu::Layout l;
    l.header = HeaderOffsets<Header>();
    TypeBits<tdb69::TypeDef, tdb69::TypeImpl>(l, false);

    using M = tdb69::MethodDef;
    using MI = tdb83::MethodImpl;
    l.method.size = sizeof(M);
    l.method.detailSize = sizeof(MI);
    l.method.detail = cu::BitsOf<M>([](M& s) { s.implId = Ones<decltype(s.implId)>(); });
    l.method.name = {{cu::Record::Detail, cu::BitsOf<MI>([](MI& s) { s.nameOffset = Ones<decltype(s.nameOffset)>(); })}};
    l.method.attributes = {{cu::Record::Detail, cu::BitsOf<MI>([](MI& s) { s.flags = Ones<decltype(s.flags)>(); })}};
    l.method.signature = {{cu::Record::Main, cu::BitsOf<M>([](M& s) { s.params = Ones<decltype(s.params)>(); })}};
    l.method.code = cu::BitsOf<M>([](M& s) { s.function = reinterpret_cast<void*>(Ones<std::uintptr_t>()); });
    l.codeIsAddress = true;

    using F = tdb69::FieldDef;
    using FI = tdb69::FieldImpl;
    l.field.size = sizeof(F);
    l.field.detailSize = sizeof(FI);
    l.field.detail = cu::BitsOf<F>([](F& s) { s.implId = Ones<decltype(s.implId)>(); });
    l.field.name = {{cu::Record::Detail, cu::BitsOf<FI>([](FI& s) { s.nameOffset = Ones<decltype(s.nameOffset)>(); })}};
    l.field.attributes = {{cu::Record::Detail, cu::BitsOf<FI>([](FI& s) { s.flags = Ones<decltype(s.flags)>(); })}};
    l.field.offset = {{cu::Record::Main, cu::BitsOf<F>([](F& s) { s.offset = Ones<decltype(s.offset)>(); })}};
    l.field.type = {{cu::Record::Detail, cu::BitsOf<FI>([](FI& s) { s.fieldType = Ones<decltype(s.fieldType)>(); })}};
    l.field.literal = {{cu::Record::Detail, cu::BitsOf<FI>([](FI& s) { s.initDataLo = Ones<decltype(s.initDataLo)>(); })},
                       {cu::Record::Detail, cu::BitsOf<FI>([](FI& s) { s.initDataHi = Ones<decltype(s.initDataHi)>(); })}};

    SharedBits<tdb69::ParamDef>(l);
    return l;
}

}  // namespace

cu::Layout LayoutFor(std::uint32_t version) {
    switch (version) {
    case 83: return Packed<tdb83::Header, tdb83::TypeDef, tdb83::TypeImpl>(true);
    case 71: return Packed<tdb71::Header, tdb71::TypeDef, tdb71::TypeImpl>(false);
    case 70: return Wide<tdb69::Header70>();
    case 69: return Wide<tdb69::Header>();
    default:
        throw std::runtime_error("the type database is version " + std::to_string(version) +
                                 "; the RE Engine layer reads versions 83 (Requiem), 71 (Resident Evil 4, Monster Hunter Rise), 70 (Resident Evil 2, 3 "
                                 "and 7) and 69 (Village)");
    }
}

}  // namespace uht::re::rt
