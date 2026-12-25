// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// The IL2CPP runtime's C API, as GameAssembly.dll exports it. Every game the
// backend serves exports these names; a missing one throws at startup naming it.
// The structs are opaque except for an object's class pointer, checked on a made
// string by CheckObjects, and a method's code pointer, which the code
// calls through. Strings and arrays are read through the runtime's own exports
// and the header sizes it reports.

// What IL2CPP throws, as C++, for a managed exception: GameAssembly's own type, matched
// by its name (.?AUIl2CppExceptionWrapper@@) when caught here.
struct Il2CppExceptionWrapper {
    void* ex;
};

namespace uht::il2cpp {

struct Domain;
struct Assembly;
struct Image;
struct Class;
struct Type;
struct Field;
struct Property;
struct Thread;

struct Object {
    Class* klass;
};

struct String;
struct Array;

struct Method {
    void* pointer;  // the compiled code: R fn(this?, args..., const Method*)
};

// The element type codes of Il2CppTypeEnum that the backend reads.
enum TypeCode : int {
    kVoid = 0x01,
    kBoolean = 0x02,
    kChar = 0x03,
    kI1 = 0x04,
    kU1 = 0x05,
    kI2 = 0x06,
    kU2 = 0x07,
    kI4 = 0x08,
    kU4 = 0x09,
    kI8 = 0x0a,
    kU8 = 0x0b,
    kR4 = 0x0c,
    kR8 = 0x0d,
    kString = 0x0e,
    kPtr = 0x0f,
    kValueType = 0x11,
    kClass = 0x12,
    kGenericInst = 0x15,
    kI = 0x18,
    kU = 0x19,
    kObject = 0x1c,
    kSzArray = 0x1d,
};

// What keeps an object from the collector: a number of 32 bits in older Unity, a pointer in Unity 6 (read in 6000.3.9's
// il2cpp_gchandle_free). Kept whole, either goes back to the runtime as it came.
using GcHandle = std::uintptr_t;

constexpr std::uint32_t kFieldStatic = 0x0010;
constexpr std::uint32_t kFieldLiteral = 0x0040;
constexpr std::uint32_t kMethodStatic = 0x0010;

struct Api {
    Domain* (*domain_get)();
    const Assembly** (*domain_get_assemblies)(const Domain*, std::size_t*);
    Thread* (*thread_attach)(Domain*);
    void (*thread_detach)(Thread*);
    const Image* (*assembly_get_image)(const Assembly*);
    const char* (*image_get_name)(const Image*);
    std::size_t (*image_get_class_count)(const Image*);
    Class* (*image_get_class)(const Image*, std::size_t);
    Class* (*class_from_name)(const Image*, const char*, const char*);
    const char* (*class_get_name)(Class*);
    const char* (*class_get_namespace)(Class*);
    Class* (*class_get_parent)(Class*);
    Class* (*class_get_declaring_type)(Class*);
    const Image* (*class_get_image)(Class*);
    bool (*class_is_valuetype)(const Class*);
    bool (*class_is_enum)(const Class*);
    const Type* (*class_enum_basetype)(Class*);
    bool (*class_is_subclass_of)(Class*, Class*, bool);
    bool (*class_is_assignable_from)(Class*, Class*);
    const Type* (*class_get_type)(Class*);
    Field* (*class_get_fields)(Class*, void**);
    Field* (*class_get_field_from_name)(Class*, const char*);
    const Property* (*class_get_property_from_name)(Class*, const char*);
    const Method* (*class_get_methods)(Class*, void**);
    const Method* (*class_get_method_from_name)(Class*, const char*, int);
    const Method* (*property_get_get_method)(const Property*);
    const char* (*method_get_name)(const Method*);
    std::uint32_t (*method_get_param_count)(const Method*);
    const Type* (*method_get_param)(const Method*, std::uint32_t);
    const Type* (*method_get_return_type)(const Method*);
    std::uint32_t (*method_get_flags)(const Method*, std::uint32_t*);
    std::uint32_t (*method_get_token)(const Method*);
    Class* (*method_get_class)(const Method*);
    const char* (*field_get_name)(Field*);
    const Type* (*field_get_type)(Field*);
    std::size_t (*field_get_offset)(Field*);
    int (*field_get_flags)(Field*);
    void (*field_static_get_value)(Field*, void*);
    void (*field_static_set_value)(Field*, void*);
    int (*type_get_type)(const Type*);
    // Not exported by every IL2CPP build; null where it is missing.
    bool (*type_is_byref)(const Type*);
    Class* (*class_from_type)(const Type*);
    Object* (*type_get_object)(const Type*);
    Class* (*object_get_class)(Object*);
    void* (*object_unbox)(Object*);
    Object* (*value_box)(Class*, void*);
    Object* (*object_new)(Class*);
    GcHandle (*gchandle_new)(Object*, bool);
    void (*gchandle_free)(GcHandle);
    Object* (*runtime_invoke)(const Method*, void*, void**, Object**);
    void (*runtime_class_init)(Class*);
    String* (*string_new)(const char*);
    std::int32_t (*string_length)(String*);
    char16_t* (*string_chars)(String*);
    std::uint32_t (*array_length)(Array*);
    // Only 3D makes an array; null where a build does not export it.
    Array* (*array_new)(Class* element, std::uintptr_t length);
    std::int32_t (*object_header_size)();
    std::int32_t (*array_object_header_size)();
    Class* (*class_get_element_class)(Class*);
    std::int32_t (*class_value_size)(Class*, std::uint32_t*);
    void* (*resolve_icall)(const char*);
    void (*format_exception)(const Object*, char*, int);
};

// The API of the GameAssembly.dll loaded in this process. Throws when a name is
// not exported.
const Api& Load(void* gameAssembly);
const Api& Get();

// Checks that an object's first word is its class, as il2cpp_object_get_class
// reads it, on a string made for the purpose. Throws when it is not. Needs an
// attached thread.
void CheckObjects();

// What the runtime reports as an object's header: where a value type's fields
// start in its boxed form.
std::size_t ObjectHeader();
std::uint32_t Length(Array* array);
// An array's first element, at the header size the runtime reports for arrays.
void* Elements(Array* array);

std::string Utf8(String* s);

// The type and message of a managed exception IL2CPP threw through compiled code.
std::string Describe(const Object* exception);

}  // namespace uht::il2cpp
