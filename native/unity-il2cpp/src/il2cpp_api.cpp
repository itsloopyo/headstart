// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "il2cpp_api.h"

#include <Windows.h>

#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

namespace uht::il2cpp {
namespace {

namespace log = ::cameraunlock::logging;

Api g_api{};
bool g_loaded = false;
std::size_t g_objectHeader = 0;
std::size_t g_arrayHeader = 0;

constexpr int kExceptionTextBytes = 2048;

template <class F>
void Bind(HMODULE module, F& slot, const char* name) {
    FARPROC p = GetProcAddress(module, name);
    if (!p) throw std::runtime_error(std::string("GameAssembly.dll does not export ") + name);
    slot = reinterpret_cast<F>(p);
}

}  // namespace

const Api& Load(void* gameAssembly) {
    if (g_loaded) return g_api;
    const auto m = static_cast<HMODULE>(gameAssembly);
    Api& a = g_api;
#define UHT_BIND(field) Bind(m, a.field, "il2cpp_" #field)
    UHT_BIND(domain_get);
    UHT_BIND(domain_get_assemblies);
    UHT_BIND(thread_attach);
    UHT_BIND(thread_detach);
    UHT_BIND(assembly_get_image);
    UHT_BIND(image_get_name);
    UHT_BIND(image_get_class_count);
    UHT_BIND(image_get_class);
    UHT_BIND(class_from_name);
    UHT_BIND(class_get_name);
    UHT_BIND(class_get_namespace);
    UHT_BIND(class_get_parent);
    UHT_BIND(class_get_declaring_type);
    UHT_BIND(class_get_image);
    UHT_BIND(class_is_valuetype);
    UHT_BIND(class_is_enum);
    UHT_BIND(class_enum_basetype);
    UHT_BIND(class_is_subclass_of);
    UHT_BIND(class_is_assignable_from);
    UHT_BIND(class_get_type);
    UHT_BIND(class_get_fields);
    UHT_BIND(class_get_field_from_name);
    UHT_BIND(class_get_property_from_name);
    UHT_BIND(class_get_methods);
    UHT_BIND(class_get_method_from_name);
    UHT_BIND(property_get_get_method);
    UHT_BIND(method_get_name);
    UHT_BIND(method_get_param_count);
    UHT_BIND(method_get_param);
    UHT_BIND(method_get_return_type);
    UHT_BIND(method_get_flags);
    UHT_BIND(method_get_token);
    UHT_BIND(method_get_class);
    UHT_BIND(field_get_name);
    UHT_BIND(field_get_type);
    UHT_BIND(field_get_offset);
    UHT_BIND(field_get_flags);
    UHT_BIND(field_static_get_value);
    UHT_BIND(field_static_set_value);
    UHT_BIND(type_get_type);
    UHT_BIND(class_from_type);
    UHT_BIND(type_get_object);
    UHT_BIND(object_get_class);
    UHT_BIND(object_unbox);
    UHT_BIND(value_box);
    UHT_BIND(object_new);
    UHT_BIND(gchandle_new);
    UHT_BIND(gchandle_free);
    UHT_BIND(runtime_invoke);
    UHT_BIND(runtime_class_init);
    UHT_BIND(string_new);
    UHT_BIND(string_length);
    UHT_BIND(string_chars);
    UHT_BIND(array_length);
    UHT_BIND(object_header_size);
    UHT_BIND(array_object_header_size);
    UHT_BIND(class_get_element_class);
    UHT_BIND(class_value_size);
    UHT_BIND(resolve_icall);
    UHT_BIND(format_exception);
#undef UHT_BIND
    a.type_is_byref = reinterpret_cast<decltype(a.type_is_byref)>(GetProcAddress(m, "il2cpp_type_is_byref"));
    a.array_new = reinterpret_cast<decltype(a.array_new)>(GetProcAddress(m, "il2cpp_array_new"));
    g_objectHeader = static_cast<std::size_t>(a.object_header_size());
    g_arrayHeader = static_cast<std::size_t>(a.array_object_header_size());
    if (g_objectHeader < sizeof(Object) || g_arrayHeader <= g_objectHeader)
        throw std::runtime_error("GameAssembly.dll reports an object header of " + std::to_string(g_objectHeader) + " bytes and an array header of " +
                                 std::to_string(g_arrayHeader));
    g_loaded = true;
    return g_api;
}

const Api& Get() { return g_api; }

void CheckObjects() {
    String* s = g_api.string_new("uht");
    Object* o = reinterpret_cast<Object*>(s);
    if (!s || g_api.object_get_class(o) != o->klass)
        throw std::runtime_error("il2cpp_object_get_class does not read a made string's class from its first word");
    log::Line("il2cpp: an object's class is its first word, its header %zu bytes, an array's elements at +%zu", g_objectHeader, g_arrayHeader);
}

std::size_t ObjectHeader() { return g_objectHeader; }

std::uint32_t Length(Array* array) { return g_api.array_length(array); }

void* Elements(Array* array) { return reinterpret_cast<char*>(array) + g_arrayHeader; }

std::string Describe(const Object* exception) {
    char text[kExceptionTextBytes] = {};
    Get().format_exception(exception, text, kExceptionTextBytes);
    return text;
}

std::string Utf8(String* s) {
    if (!s) return {};
    const std::int32_t length = g_api.string_length(s);
    if (length <= 0) return {};
    const auto* w = reinterpret_cast<const wchar_t*>(g_api.string_chars(s));
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, length, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, length, out.data(), n, nullptr, nullptr);
    return out;
}

}  // namespace uht::il2cpp
