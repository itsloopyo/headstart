// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <functional>
#include <string>

// The handful of Mono embedding exports the bootstrap calls, read from the
// game's own Mono module. Unity ships two runtimes under these names: the
// legacy mono.dll (Unity 2017 and older, .NET 3.5 profile) and
// mono-2.0-bdwgc.dll (MonoBleedingEdge, .NET 4.x). Both export the same C API.
namespace uht::mono {

struct MonoDomain;
struct MonoAssembly;
struct MonoImage;
struct MonoClass;
struct MonoClassField;
struct MonoMethod;
struct MonoObject;
struct MonoString;
struct MonoThread;

struct Api {
    HMODULE module = nullptr;
    std::wstring moduleName;
    // True for MonoBleedingEdge (.NET 4.x class libraries), false for the legacy runtime.
    bool bleedingEdge = false;

    MonoDomain* (*get_root_domain)() = nullptr;
    MonoImage* (*get_corlib)() = nullptr;
    MonoThread* (*thread_attach)(MonoDomain*) = nullptr;
    MonoAssembly* (*domain_assembly_open)(MonoDomain*, const char*) = nullptr;
    MonoImage* (*assembly_get_image)(MonoAssembly*) = nullptr;
    MonoClass* (*class_from_name)(MonoImage*, const char*, const char*) = nullptr;
    MonoClassField* (*class_get_field_from_name)(MonoClass*, const char*) = nullptr;
    MonoMethod* (*class_get_method_from_name)(MonoClass*, const char*, int) = nullptr;
    MonoObject* (*runtime_invoke)(MonoMethod*, void*, void**, MonoObject**) = nullptr;
    MonoString* (*string_new)(MonoDomain*, const char*) = nullptr;
    MonoClass* (*object_get_class)(MonoObject*) = nullptr;
    MonoClass* (*class_get_parent)(MonoClass*) = nullptr;
    char* (*string_to_utf8)(MonoString*) = nullptr;
    // mono_free, or g_free in the legacy runtime, which exports no mono_free.
    void (*free)(void*) = nullptr;
    void (*add_internal_call)(const char*, const void*) = nullptr;
};

// The loaded module that exports mono_get_root_domain, or nullptr while none is
// loaded yet. Throws when one is found but lacks an export the bootstrap needs.
const Api* Find();

// Find()'s answer once that runtime has a root domain and its corlib, otherwise nullptr: mono_init sets the root
// domain first and loads corlib after it, so a launch can be caught with the domain there and mono_get_corlib null.
const Api* Up();

// Waits for Up, then does `run` on a thread made after that, waits for it and throws what it threw. The legacy
// mono.dll learns of a thread as the thread starts, and mono_thread_attach crashes the game on one that is older
// than the DLL: The Forest, with the backend loaded into it before its mono.dll (2026-12-27).
void WhenUp(const std::function<void(const Api&, MonoDomain*)>& run);

// A managed string as UTF-8. Mono answers nothing for UTF-16 it cannot convert (a lone
// surrogate), and the result says so in its place.
std::string Text(const Api& api, MonoString* text);

// The text of a managed exception, for the log.
std::string Describe(const Api& api, MonoObject* exception);

}  // namespace uht::mono
