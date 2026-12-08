// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cstdint>
#include <cstring>
#include <string>

#include "check.h"
#include "method_info.h"

namespace {

using uht::il2cpp::FindMethodShape;
using uht::il2cpp::MethodFacts;
using uht::il2cpp::MethodShape;

int g_name, g_class, g_return;

MethodFacts Facts() {
    MethodFacts f;
    f.name = &g_name;
    f.klass = &g_class;
    f.returnType = &g_return;
    f.token = 0x06001234;
    f.flags = 0x0096;
    f.iflags = 0x0080;
    f.paramCount = 2;
    return f;
}

// A MethodInfo laid out with the name at word `nameAt` and the token `pointersAfter` pointers past the return type.
struct Image {
    alignas(8) std::uint8_t bytes[0x80]{};

    Image(std::size_t nameAt, std::size_t pointersAfter, const MethodFacts& f) {
        auto** words = reinterpret_cast<const void**>(bytes);
        words[nameAt] = f.name;
        words[nameAt + 1] = f.klass;
        words[nameAt + 2] = f.returnType;
        Tail((nameAt + 3 + pointersAfter) * 8, f);
    }
    void Tail(std::size_t at, const MethodFacts& f) {
        std::memcpy(bytes + at, &f.token, 4);
        std::memcpy(bytes + at + 4, &f.flags, 2);
        std::memcpy(bytes + at + 6, &f.iflags, 2);
        bytes[at + 10] = f.paramCount;
    }
};

void Shapes() {
    // As V Rising's and Trailmakers' GameAssembly.dll exports read it: name +0x18, class +0x20,
    // return type +0x28, token +0x48, flags +0x4C, implementation flags +0x4E, parameter count +0x52.
    const MethodFacts f = Facts();
    MethodShape shape;
    std::string why;
    Image current(3, 3, f);
    CHECK(FindMethodShape(current.bytes, f, shape, why));
    CHECK(shape.size == 0x58);
    CHECK(shape.virtualPointer);

    // Before the second code pointer: everything a pointer earlier.
    Image older(2, 3, f);
    CHECK(FindMethodShape(older.bytes, f, shape, why));
    CHECK(shape.size == 0x50);
    CHECK(!shape.virtualPointer);
}

void Refusals() {
    const MethodFacts f = Facts();
    MethodShape shape;
    std::string why;

    MethodFacts otherCount = f;
    otherCount.paramCount = 3;
    Image wrongCount(3, 3, f);
    CHECK(!FindMethodShape(wrongCount.bytes, otherCount, shape, why));
    CHECK(why.find("token, flags and parameter count") != std::string::npos);

    Image noName(3, 3, f);
    std::memset(noName.bytes + 0x18, 0, 8);
    CHECK(!FindMethodShape(noName.bytes, f, shape, why));
    CHECK(why.find("name, class and return type") != std::string::npos);

    Image twoTails(3, 3, f);
    twoTails.Tail((3 + 3 + 1) * 8, f);
    CHECK(!FindMethodShape(twoTails.bytes, f, shape, why));
    CHECK(why.find("at 2 places") != std::string::npos);
}

}  // namespace

void RunMethodInfoTests() {
    Shapes();
    Refusals();
}
