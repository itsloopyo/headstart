// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/re_engine/tdb_reader.h>

#include "check.h"
#include "rt/rt.h"
#include "rt/tdb_layout.h"

namespace {

namespace rt = uht::re::rt;
namespace cu = cameraunlock::re_engine;

void Check(bool ok, const std::string& what) {
    ++uht::test::g_checks;
    if (!ok) {
        ++uht::test::g_failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

// One database of two types, each version's way: type 1 "Foo" in "app" with a
// method "get_Bar" (static, two parameters, returning type 1) and a field
// "_baz" at 0x24 of type 1 whose init data index is split across its records;
// type 0 is the empty entry every database starts with. Every value differs
// from its neighbours, so one read from the wrong bits shows, and the method
// and the field name detail record 1, so a detail index read from the wrong
// bits shows too.
struct Built {
    // Past bit 13, so 83 and 71 keep part of it in their second piece.
    static constexpr std::uint32_t kSignatureAt = (1u << 13) + 8;
    // A different value in each piece of the field's init data index: 83 and 71
    // keep 6 bits, then 4, then 6; 69 and 70 keep 14, then 2.
    static constexpr std::uint32_t kPackedInitData = 0x1 | (0x2 << 6) | (0x3 << 10);
    static constexpr std::uint32_t kWideInitData = 0x5 | (0x2 << 14);
    static constexpr std::int32_t kEncodedCode = -0x1234;

    std::vector<std::uint8_t> strings;
    std::vector<std::uint8_t> bytes;
    std::uint32_t nameFoo = 0, nameApp = 0, nameBar = 0, nameBaz = 0;
    int nativeMarker = 0;
    std::int32_t initData[1] = {-7};
    Built() {
        auto add = [this](const char* s) {
            const auto at = static_cast<std::uint32_t>(strings.size());
            strings.insert(strings.end(), s, s + std::strlen(s) + 1);
            return at;
        };
        add("");
        nameFoo = add("Foo");
        nameApp = add("app");
        nameBar = add("get_Bar");
        nameBaz = add("_baz");
        // The parameter list: two parameters (param defs 2 and 3), returning
        // param def 1.
        bytes.resize(kSignatureAt, 0);
        const rt::ParamList list{2, 0, 1, {2}};
        const auto* p = reinterpret_cast<const std::uint8_t*>(&list);
        bytes.insert(bytes.end(), p, p + sizeof(list));
        const std::uint32_t second = 3;
        const auto* s = reinterpret_cast<const std::uint8_t*>(&second);
        bytes.insert(bytes.end(), s, s + sizeof(second));
    }
};

void ExpectReads(const void* header, const Built& b, bool direct, std::uint32_t initData, const char* version) {
    const std::string v = std::string("version ") + version + ": ";
    const cu::TdbReader l(rt::LayoutFor(static_cast<const std::uint32_t*>(header)[1]), header);
    Check(l.TypeCount() == 2, v + "two types");
    const cu::TypeView t = l.ReadType(*l.TypeAt(1));
    Check(t.self == 1 && t.parent == 2 && t.enclosing == 3 && t.elementType == 4, v + "the type's index, parent, declaring and underlying type");
    Check(t.kind == 5 && t.instanceSize == 0x40, v + "the type's object kind and size");
    Check(t.attributes == 0x20, v + "the type's flags");
    Check(t.firstMethod == 6 && t.firstField == 7 && t.detail == 1, v + "the type's members and implementation");
    const cu::TypeDetailView impl = l.ReadTypeDetail(t.detail);
    Check(impl.name == b.nameFoo && impl.nameSpace == b.nameApp, v + "the type's name and namespace");
    Check(impl.methodCount == 2 && impl.fieldCount == 1 && impl.valueSize == 0x18, v + "the type's member counts and field size");
    const cu::TypeDetailView negative = l.ReadTypeDetail(0);
    Check(negative.name == static_cast<std::uint32_t>(-2) && negative.valueSize == -3, v + "a negative name offset and field size");
    const cu::MethodView m = l.ReadMethod(0);
    Check(m.name == b.nameBar && (m.attributes & 0x10) && m.signature == Built::kSignatureAt, v + "the method's name, flags and parameter list");
    Check(direct ? m.code == &b.nativeMarker : m.encodedCode == Built::kEncodedCode, v + "the method's code");
    Check(l.ParamType(1) == 1 && l.ParamType(2) == 1 && l.ParamType(3) == 4, v + "the parameters' types");
    const cu::FieldView f = l.ReadField(0);
    Check(f.name == b.nameBaz && f.offset == 0x24 && f.type == 1 && (f.attributes & 0x10) == 0, v + "the field's name, offset and type");
    Check(f.literal == initData, v + "the field's init data index, from every piece");
    Check(l.LiteralCount() == 1 && l.LiteralAt(0) == -7, v + "the init data table");
    Check(l.CodeIsAddress() == direct, v + "where the code's address is kept");
    const cu::SignatureView list = l.ReadSignature(m.signature);
    Check(list.paramCount == 2 && list.returns == 1 && l.ParamAt(m.signature, 0) == 2 && l.ParamAt(m.signature, 1) == 3,
          v + "the parameter list");
    Check(std::string(l.Strings() + impl.name) == "Foo", v + "the string pool");
}

template <class TypeDef>
void FillTypes(TypeDef (&types)[2]) {
    types[1].index = 1;
    types[1].parent = 2;
    types[1].declaring = 3;
    types[1].underlying = 4;
    types[1].objectType = 5;
    types[1].size = 0x40;
    types[1].memberMethod = 6;
    types[1].memberField = 7;
    types[1].implIndex = 1;
    types[1].typeFlags = 0x20;
}

template <class TypeImpl>
void FillImpls(TypeImpl (&impls)[2], const Built& b) {
    impls[0].nameOffset = -2;
    impls[0].fieldSize = -3;
    impls[1].nameOffset = static_cast<std::int32_t>(b.nameFoo);
    impls[1].namespaceOffset = static_cast<std::int32_t>(b.nameApp);
    impls[1].fieldSize = 0x18;
    impls[1].numMemberFields = 1;
    impls[1].numMemberMethods = 2;
}

template <class ParamDef>
void FillParams(ParamDef (&params)[4]) {
    params[1].typeId = 1;
    params[2].typeId = 1;
    params[3].typeId = 4;
}

template <class Header>
void FillHeader(Header& h, Built& b, std::uint32_t version) {
    h.magic = 0x00424454u;
    h.version = version;
    h.numTypes = 2;
    h.numParams = 4;
    h.numInitData = 1;
    h.initData = b.initData;
    h.numStringPool = static_cast<std::uint32_t>(b.strings.size());
    h.stringPool = reinterpret_cast<const char*>(b.strings.data());
    h.bytePool = b.bytes.data();
}

template <class Header, class TypeDef, class TypeImpl>
void TestPacked(std::uint32_t version, const char* label) {
    Built b;
    TypeDef types[2] = {};
    FillTypes(types);
    TypeImpl impls[2] = {};
    FillImpls(impls, b);
    rt::tdb83::MethodDef method{};
    method.implId = 1;
    method.paramsLo = Built::kSignatureAt & 0x1FFF;
    method.paramsHi = Built::kSignatureAt >> 13;
    method.encodedOffset = Built::kEncodedCode;
    rt::tdb83::MethodImpl methodImpls[2] = {};
    methodImpls[1].flags = 0x10;
    methodImpls[1].nameOffset = b.nameBar;
    rt::tdb83::FieldDef field{};
    field.implId = 1;
    field.fieldType = 1;
    field.initDataHi = Built::kPackedInitData >> 10;
    rt::tdb83::FieldImpl fieldImpls[2] = {};
    fieldImpls[1].offset = 0x24;
    fieldImpls[1].nameOffset = b.nameBaz;
    fieldImpls[1].initDataLo = Built::kPackedInitData & 0x3F;
    fieldImpls[1].initDataMid = (Built::kPackedInitData >> 6) & 0xF;
    rt::tdb83::ParamDef params[4] = {};
    FillParams(params);
    Header h{};
    FillHeader(h, b, version);
    h.types = types;
    h.typesImpl = impls;
    h.methods = &method;
    h.methodsImpl = methodImpls;
    h.fields = &field;
    h.fieldsImpl = fieldImpls;
    h.params = params;
    ExpectReads(&h, b, false, Built::kPackedInitData, label);
}

template <class Header>
void TestWide(std::uint32_t version, const char* label) {
    Built b;
    rt::tdb69::TypeDef types[2] = {};
    FillTypes(types);
    rt::tdb69::TypeImpl impls[2] = {};
    FillImpls(impls, b);
    rt::tdb69::MethodDef method{};
    method.implId = 1;
    method.params = Built::kSignatureAt;
    method.function = &b.nativeMarker;
    rt::tdb83::MethodImpl methodImpls[2] = {};
    methodImpls[1].flags = 0x10;
    methodImpls[1].nameOffset = b.nameBar;
    rt::tdb69::FieldDef field{};
    field.implId = 1;
    field.offset = 0x24;
    rt::tdb69::FieldImpl fieldImpls[2] = {};
    fieldImpls[1].fieldType = 1;
    fieldImpls[1].nameOffset = b.nameBaz;
    fieldImpls[1].initDataLo = Built::kWideInitData & 0x3FFF;
    fieldImpls[1].initDataHi = Built::kWideInitData >> 14;
    rt::tdb69::ParamDef params[4] = {};
    FillParams(params);
    Header h{};
    FillHeader(h, b, version);
    h.types = types;
    h.typesImpl = impls;
    h.methods = &method;
    h.methodsImpl = methodImpls;
    h.fields = &field;
    h.fieldsImpl = fieldImpls;
    h.params = params;
    ExpectReads(&h, b, true, Built::kWideInitData, label);
}

void TestUnknownVersion() {
    std::string message;
    try {
        rt::LayoutFor(66);
    } catch (const std::runtime_error& e) {
        message = e.what();
    }
    Check(message.find("version 66") != std::string::npos, "a version the layer does not read is refused, naming it");
}

}  // namespace

void RunLayoutTests() {
    TestPacked<rt::tdb83::Header, rt::tdb83::TypeDef, rt::tdb83::TypeImpl>(83, "83");
    TestPacked<rt::tdb71::Header, rt::tdb71::TypeDef, rt::tdb71::TypeImpl>(71, "71");
    TestWide<rt::tdb69::Header70>(70, "70");
    TestWide<rt::tdb69::Header>(69, "69");
    TestUnknownVersion();
}
