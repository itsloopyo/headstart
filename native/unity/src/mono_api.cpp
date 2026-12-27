// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "mono_api.h"

#include <Psapi.h>

#include <chrono>
#include <exception>
#include <stdexcept>
#include <thread>
#include <vector>

namespace uht::mono {

namespace {

constexpr std::chrono::milliseconds kPollInterval{100};

std::wstring BaseName(HMODULE module) {
    wchar_t name[MAX_PATH];
    const DWORD n = GetModuleBaseNameW(GetCurrentProcess(), module, name, MAX_PATH);
    return std::wstring(name, n);
}

std::string Narrow(const std::wstring& w) {
    std::string s;
    for (wchar_t c : w) s.push_back(c < 128 ? static_cast<char>(c) : '?');
    return s;
}

template <typename F>
void Bind(HMODULE module, const std::wstring& moduleName, const char* name, F& slot) {
    FARPROC p = GetProcAddress(module, name);
    if (!p) throw std::runtime_error(Narrow(moduleName) + " exports mono_get_root_domain but not " + name);
    slot = reinterpret_cast<F>(p);
}

std::vector<HMODULE> LoadedModules() {
    std::vector<HMODULE> modules(1024);
    DWORD needed = 0;
    for (;;) {
        if (!EnumProcessModules(GetCurrentProcess(), modules.data(), static_cast<DWORD>(modules.size() * sizeof(HMODULE)),
                                &needed))
            throw std::runtime_error("EnumProcessModules failed: " + std::to_string(GetLastError()));
        if (needed <= modules.size() * sizeof(HMODULE)) break;
        modules.resize(needed / sizeof(HMODULE));
    }
    modules.resize(needed / sizeof(HMODULE));
    return modules;
}

Api BindApi(HMODULE m) {
    Api found;
    found.module = m;
    found.moduleName = BaseName(m);
    // mono-2.0-bdwgc.dll, mono-2.0-sgen.dll: every 4.x runtime Unity has shipped
    // carries "2.0" (the embedding API version) in its name; the legacy one is mono.dll.
    found.bleedingEdge = found.moduleName.find(L"2.0") != std::wstring::npos;
    Bind(m, found.moduleName, "mono_get_root_domain", found.get_root_domain);
    Bind(m, found.moduleName, "mono_get_corlib", found.get_corlib);
    Bind(m, found.moduleName, "mono_thread_attach", found.thread_attach);
    Bind(m, found.moduleName, "mono_domain_assembly_open", found.domain_assembly_open);
    Bind(m, found.moduleName, "mono_assembly_get_image", found.assembly_get_image);
    Bind(m, found.moduleName, "mono_class_from_name", found.class_from_name);
    Bind(m, found.moduleName, "mono_class_get_field_from_name", found.class_get_field_from_name);
    Bind(m, found.moduleName, "mono_class_get_method_from_name", found.class_get_method_from_name);
    Bind(m, found.moduleName, "mono_runtime_invoke", found.runtime_invoke);
    Bind(m, found.moduleName, "mono_string_new", found.string_new);
    Bind(m, found.moduleName, "mono_object_get_class", found.object_get_class);
    Bind(m, found.moduleName, "mono_class_get_parent", found.class_get_parent);
    Bind(m, found.moduleName, "mono_string_to_utf8", found.string_to_utf8);
    Bind(m, found.moduleName, GetProcAddress(m, "mono_free") ? "mono_free" : "g_free", found.free);
    Bind(m, found.moduleName, "mono_add_internal_call", found.add_internal_call);
    return found;
}

}  // namespace

const Api* Find() {
    static Api api;
    if (api.module) return &api;

    for (HMODULE m : LoadedModules()) {
        if (!GetProcAddress(m, "mono_get_root_domain")) continue;
        api = BindApi(m);
        return &api;
    }
    return nullptr;
}

const Api* Up() {
    const Api* api = Find();
    return api && api->get_root_domain() && api->get_corlib() ? api : nullptr;
}

void WhenUp(const std::function<void(const Api&, MonoDomain*)>& run) {
    const Api* api = Up();
    for (; !api; api = Up()) std::this_thread::sleep_for(kPollInterval);
    std::exception_ptr thrown;
    std::thread([&] {
        try {
            run(*api, api->get_root_domain());
        } catch (...) {
            thrown = std::current_exception();
        }
    }).join();
    if (thrown) std::rethrow_exception(thrown);
}

std::string Text(const Api& api, MonoString* text) {
    char* utf8 = api.string_to_utf8(text);
    if (!utf8) return "(Mono could not convert this text to UTF-8)";
    std::string s(utf8);
    api.free(utf8);
    return s;
}

std::string Describe(const Api& api, MonoObject* exception) {
    // The legacy runtime exports no mono_object_to_string, so ToString is called as a
    // method. runtime_invoke does not dispatch virtually: the override nearest the
    // exception's own class is the one to call.
    MonoMethod* toString = nullptr;
    for (MonoClass* c = api.object_get_class(exception); c && !toString; c = api.class_get_parent(c)) {
        toString = api.class_get_method_from_name(c, "ToString", 0);
    }
    if (!toString) return "(the exception has no ToString)";
    MonoObject* inner = nullptr;
    MonoObject* text = api.runtime_invoke(toString, exception, nullptr, &inner);
    if (inner || !text) return "(the exception's ToString threw too)";
    return Text(api, reinterpret_cast<MonoString*>(text));
}

}  // namespace uht::mono
