// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <jni.h>
#include <jvmti.h>

#include <stdexcept>
#include <string>
#include <vector>

// JNI and JVMTI calls that turn the VM's errors into C++ exceptions.
namespace uht::java::jni {

// The pending Java exception as text, cleared; empty when there is none.
std::string TakeException(JNIEnv* env);

// Throws, saying `what` and the pending Java exception, when there is one.
void Check(JNIEnv* env, const std::string& what);

template <class T>
T Need(JNIEnv* env, T value, const std::string& what) {
    Check(env, what);
    if (!value) throw std::runtime_error(what + " came back null");
    return value;
}

void Jvmti(jvmtiError e, const char* what);

std::string String(JNIEnv* env, jstring s);

jstring JavaString(JNIEnv* env, const std::wstring& s);

jobjectArray Strings(JNIEnv* env, const std::vector<std::string>& values);

std::string SystemProperty(JNIEnv* env, const char* name);

// A global reference to the loaded class named `binaryName` ("net.minecraft.client.Minecraft"),
// or null when none is loaded.
jclass LoadedClass(jvmtiEnv* jvmti, JNIEnv* env, const std::string& binaryName);

}  // namespace uht::java::jni
