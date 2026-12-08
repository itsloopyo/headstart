// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "jni_support.h"

#include <algorithm>

#include "profile_shared.h"

namespace uht::java::jni {

std::string TakeException(JNIEnv* env) {
    if (!env->ExceptionCheck()) return {};
    jthrowable t = env->ExceptionOccurred();
    env->ExceptionClear();
    jclass throwable = env->FindClass("java/lang/Throwable");
    jmethodID toString = env->GetMethodID(throwable, "toString", "()Ljava/lang/String;");
    jmethodID getCause = env->GetMethodID(throwable, "getCause", "()Ljava/lang/Throwable;");
    std::string text;
    constexpr int kMaxCauses = 8;
    for (int depth = 0; t && depth < kMaxCauses; ++depth) {
        auto s = static_cast<jstring>(env->CallObjectMethod(t, toString));
        if (env->ExceptionCheck() || !s) {
            env->ExceptionClear();
            break;
        }
        const char* chars = env->GetStringUTFChars(s, nullptr);
        text += (text.empty() ? "" : "; caused by ") + std::string(chars);
        env->ReleaseStringUTFChars(s, chars);
        t = static_cast<jthrowable>(env->CallObjectMethod(t, getCause));
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            break;
        }
    }
    return text;
}

void Check(JNIEnv* env, const std::string& what) {
    if (std::string e = TakeException(env); !e.empty()) throw std::runtime_error(what + ": " + e);
}

void Jvmti(jvmtiError e, const char* what) {
    if (e != JVMTI_ERROR_NONE) throw std::runtime_error(std::string(what) + " failed with JVMTI error " + std::to_string(e));
}

std::string String(JNIEnv* env, jstring s) {
    if (!s) return {};
    const char* chars = env->GetStringUTFChars(s, nullptr);
    std::string out(chars);
    env->ReleaseStringUTFChars(s, chars);
    return out;
}

jstring JavaString(JNIEnv* env, const std::wstring& s) {
    static_assert(sizeof(wchar_t) == sizeof(jchar), "Windows' wchar_t is UTF-16, as a Java string is");
    jstring out = env->NewString(reinterpret_cast<const jchar*>(s.data()), static_cast<jsize>(s.size()));
    Check(env, "making a Java string of " + uht::profile::Narrow(s));
    return out;
}

jobjectArray Strings(JNIEnv* env, const std::vector<std::string>& values) {
    jclass stringClass = env->FindClass("java/lang/String");
    jobjectArray out = Need(env, env->NewObjectArray(static_cast<jsize>(values.size()), stringClass, nullptr), "a String[]");
    for (std::size_t i = 0; i < values.size(); ++i) {
        jstring s = env->NewStringUTF(values[i].c_str());
        env->SetObjectArrayElement(out, static_cast<jsize>(i), s);
        env->DeleteLocalRef(s);
    }
    Check(env, "filling a String[]");
    return out;
}

std::string SystemProperty(JNIEnv* env, const char* name) {
    jclass system = Need(env, env->FindClass("java/lang/System"), "java.lang.System");
    jmethodID get = Need(env, env->GetStaticMethodID(system, "getProperty", "(Ljava/lang/String;)Ljava/lang/String;"),
                         "System.getProperty");
    jstring key = env->NewStringUTF(name);
    auto value = static_cast<jstring>(env->CallStaticObjectMethod(system, get, key));
    Check(env, std::string("System.getProperty(") + name + ")");
    return String(env, value);
}

jclass LoadedClass(jvmtiEnv* jvmti, JNIEnv* env, const std::string& binaryName) {
    std::string want = "L" + binaryName + ";";
    std::replace(want.begin(), want.end(), '.', '/');
    jint count = 0;
    jclass* classes = nullptr;
    Jvmti(jvmti->GetLoadedClasses(&count, &classes), "GetLoadedClasses");
    jclass found = nullptr;
    for (jint i = 0; i < count; ++i) {
        char* signature = nullptr;
        if (!found && jvmti->GetClassSignature(classes[i], &signature, nullptr) == JVMTI_ERROR_NONE) {
            if (want == signature) found = static_cast<jclass>(env->NewGlobalRef(classes[i]));
            jvmti->Deallocate(reinterpret_cast<unsigned char*>(signature));
        }
        env->DeleteLocalRef(classes[i]);
    }
    jvmti->Deallocate(reinterpret_cast<unsigned char*>(classes));
    return found;
}

}  // namespace uht::java::jni
