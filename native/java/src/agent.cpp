// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "agent.h"

#include <Windows.h>

#include <chrono>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "ansi_path.h"
#include "jni_support.h"
#include "jvm_path.h"
#include "module_path.h"
#include "paths.h"
#include "wine_host.h"
#include "profile_shared.h"

namespace uht::java::agent {
namespace {

namespace log = cameraunlock::logging;
namespace fs = std::filesystem;

using uht::profile::Narrow;

void SetProperties(JNIEnv* env, const order::Order& o) {
    jclass system = jni::Need(env, env->FindClass("java/lang/System"), "java.lang.System");
    jmethodID set = jni::Need(env, env->GetStaticMethodID(system, "setProperty", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;"),
                              "System.setProperty");
    for (const auto& [key, value] : o.properties) {
        env->CallStaticObjectMethod(system, set, jni::JavaString(env, key), jni::JavaString(env, ForJvm(value)));
        jni::Check(env, "System.setProperty(" + Narrow(key) + ")");
        log::Line("agent: property %s=%s", Narrow(key).c_str(), Narrow(value).c_str());
    }
}

using OnAttach = jint(JNICALL*)(JavaVM*, char*, void*);

// The Java runtime's own instrument.dll, beside the jvm.dll this process runs.
OnAttach LoadInstrument() {
    // jvm.dll is <runtime>\bin\server\jvm.dll; the runtime's own instrument.dll is in bin.
    HMODULE jvm = GetModuleHandleW(L"jvm.dll");
    if (!jvm) throw std::runtime_error("jvm.dll is not loaded in this process");
    const fs::path bin = fs::path(ModulePath(jvm, "jvm.dll")).parent_path().parent_path();
    // instrument.dll imports jli.dll by name, and a game's own launcher loads jvm.dll by its
    // path, which leaves bin off the search path: loaded first by its path, the import binds to it.
    for (const wchar_t* name : {L"jli.dll", L"instrument.dll"})
        if (!LoadLibraryW((bin / name).c_str()))
            throw std::runtime_error("could not load " + Narrow((bin / name).wstring()) + " (error " + std::to_string(GetLastError()) + ")");
    const auto onAttach = reinterpret_cast<OnAttach>(GetProcAddress(GetModuleHandleW(L"instrument.dll"), "Agent_OnAttach"));
    if (!onAttach) throw std::runtime_error(Narrow((bin / L"instrument.dll").wstring()) + " exports no Agent_OnAttach");
    return onAttach;
}

}  // namespace

std::optional<order::Order> TakeOrder(const fs::path& dir) {
    const auto pid = uht::wine_host::FilePid();
    if (!pid) {
        log::Line("order: this Wine version cannot report the Unix process id for package loading");
        return std::nullopt;
    }
    const std::wstring file = paths::ForFolder(dir.wstring(), paths::FromOs()).Order(*pid);
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return std::nullopt;
        throw std::runtime_error("could not look for the order " + Narrow(file) + " (error " + std::to_string(error) + ")");
    }
    order::Order o = order::Parse(uht::profile::detail::ReadFile(file), Narrow(file));
    if (!DeleteFileW(file.c_str()))
        throw std::runtime_error("the order " + Narrow(file) + " could not be deleted (error " + std::to_string(GetLastError()) + ")");
    const unsigned long long started = uht::wine_host::Started(*pid);
    if (o.processStarted != started) {
        log::Line("order: %s was left for a process started at %llu, and this one started at %llu; deleted, not loaded",
                  Narrow(file).c_str(), o.processStarted, started);
        return std::nullopt;
    }
    return o;
}

void Run(JNIEnv* env, JavaVM* vm, const order::Order& o) {
    const auto started = std::chrono::steady_clock::now();
    log::Line("agent: %s %s from %s, Java %s", o.id.c_str(), o.version.c_str(), Narrow(o.package).c_str(),
              jni::SystemProperty(env, "java.version").c_str());
    SetProperties(env, o);
    const OnAttach onAttach = LoadInstrument();

    // Agent_OnAttach is the entry the JVMTI specification gives an agent library loaded into a
    // live VM. Called here rather than through the VM's attach mechanism, it loads the agent
    // even under -XX:-EnableDynamicAgentLoading; the agent's agentmain runs on this thread.
    // The JVM opens the jar by a path in the ANSI code page: given a UTF-8 path through a folder
    // named "prüfung" it failed with "Error opening zip file", and given the ANSI one it loaded.
    std::string options = ansi::Path(ForJvm(o.jar));
    const jint rc = onAttach(vm, options.data(), nullptr);
    const long long ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    if (rc != JNI_OK)
        throw std::runtime_error("instrument.dll's Agent_OnAttach returned " + std::to_string(rc) + " for " + Narrow(o.jar) +
                                 " after " + std::to_string(ms) + " ms; the JVM's own reason is on the game's standard error");
    log::Line("agent: %s started in %lld ms", Narrow(o.jar).c_str(), ms);
    log::Line("backend: running, %s %s drives the game and logs to its own folder", o.id.c_str(), o.version.c_str());
}

}  // namespace uht::java::agent
