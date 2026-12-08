// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "host.h"

#include <jvmti.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "ansi_path.h"
#include "class_patch.h"
#include "config.h"
#include "feature_log.h"
#include "gates.h"
#include "host_keys.h"
#include "hotkeys.h"
#include "jni_support.h"
#include "minecraft_frame.h"
#include "pose_applier.h"
#include "profile.h"
#include "profile_shared.h"
#include "trackers.h"

namespace uht::java::host {
namespace {

namespace log = cameraunlock::logging;
namespace fs = std::filesystem;

using uht::profile::Narrow;

// How long a game whose main class has loaded may take to load the probe class
// (Minecraft loads it before its window opens).
constexpr auto kProbeWait = std::chrono::seconds(120);
constexpr auto kProbePoll = std::chrono::milliseconds(500);

// Host.frame(in, gates, out): the slots of `in` and `out`. Minecraft.java reads and
// writes the same slots.
enum FrameIn : int { kInYaw, kInPitch, kInX, kInY, kInZ, kInFov, kInCount };
enum FrameOut : int {
    kOutYaw,
    kOutPitch,
    kOutRollZ,
    kOutX,
    kOutY,
    kOutZ,
    kOutHeadYaw,
    kOutHeadPitch,
    kOutHeadRoll,
    kOutApplies,
    kOutCount
};

// What the natives share once the host is up.
struct Live {
    profile::Profile profile;
    gates::Set gates;
    // Host.frame's gate values, sized to gates.paths once and filled each frame.
    std::vector<double> gateValues;
    view::Trackers* trackers = nullptr;
    std::unique_ptr<view::PoseApplier> applier;
    jclass host = nullptr;
    jmethodID clip = nullptr;
    bool clipFailureLogged = false;
};
Live* g_live = nullptr;

struct LeanContext {
    JNIEnv* env;
};

cameraunlock::camera::LeanObstruction LeanQuery(void* context, const cameraunlock::math::Vec3& start,
                                                const cameraunlock::math::Vec3& direction, float maxDistance) {
    JNIEnv* env = static_cast<LeanContext*>(context)->env;
    const double radius = g_live->profile.collision.radiusCm;
    const double reach = maxDistance + radius;
    double sx, sy, sz, ex, ey, ez;
    minecraft::FromShared(Vec3{start.x, start.y, start.z}, sx, sy, sz);
    minecraft::FromShared(Vec3{start.x + direction.x * reach, start.y + direction.y * reach, start.z + direction.z * reach},
                          ex, ey, ez);
    const double hit = env->CallStaticDoubleMethod(g_live->host, g_live->clip, sx, sy, sz, ex, ey, ez);
    if (std::string e = jni::TakeException(env); !e.empty()) {
        if (!g_live->clipFailureLogged) log::Line("lean: the block query threw, so this lean is not kept out of walls: %s", e.c_str());
        g_live->clipFailureLogged = true;
        return {};
    }
    if (std::isnan(hit)) return {};
    if (hit < 0) return {true, false, 0.0f};
    // A ray stands in for a sweep: it reaches `radius` past the lean and the
    // eye stops that far short of what it hits.
    return {true, true, static_cast<float>(std::max(0.0, hit * 100.0 - radius))};
}

jboolean JNICALL Frame(JNIEnv* env, jclass, jdoubleArray in, jdoubleArray gateValues, jdoubleArray out) {
    try {
        double i[kInCount];
        env->GetDoubleArrayRegion(in, 0, kInCount, i);
        std::vector<double>& values = g_live->gateValues;
        const jsize count = env->GetArrayLength(gateValues);
        if (static_cast<std::size_t>(count) != values.size())
            throw std::logic_error("the host read " + std::to_string(count) + " gate paths of " + std::to_string(values.size()));
        if (count > 0) env->GetDoubleArrayRegion(gateValues, 0, count, values.data());

        Vec3 location;
        Rot rotation;
        minecraft::ToShared(minecraft::View{i[kInYaw], i[kInPitch], i[kInX], i[kInY], i[kInZ]}, location, rotation);
        LeanContext lean{env};
        view::LeanQuery query{g_live->profile.collision.enabled ? &LeanQuery : nullptr, &lean};
        g_live->applier->Compute(0, location, rotation, i[kInFov], [&] { return gates::HeldBy(g_live->gates, values.data()); },
                                 query);
        pose::HeadPose head;
        const bool applies = g_live->applier->Last(head);
        double rollZ = 0;
        const minecraft::View v = minecraft::FromShared(location, rotation, rollZ);
        double o[kOutCount];
        o[kOutYaw] = v.yaw;
        o[kOutPitch] = v.pitch;
        o[kOutRollZ] = rollZ;
        o[kOutX] = v.x;
        o[kOutY] = v.y;
        o[kOutZ] = v.z;
        o[kOutHeadYaw] = head.yaw;
        o[kOutHeadPitch] = head.pitch;
        o[kOutHeadRoll] = head.roll;
        o[kOutApplies] = applies ? 1.0 : 0.0;
        env->SetDoubleArrayRegion(out, 0, kOutCount, o);
        return applies ? JNI_TRUE : JNI_FALSE;
    } catch (const std::exception& e) {
        jclass ise = env->FindClass("java/lang/IllegalStateException");
        env->ThrowNew(ise, e.what());
        return JNI_FALSE;
    }
}

void JNICALL Log(JNIEnv* env, jclass, jstring line) { log::Line("%s", jni::String(env, line).c_str()); }

// The class the JVM was started with, the first word of sun.java.command.
std::string MainClass(JNIEnv* env) {
    const std::string command = jni::SystemProperty(env, "sun.java.command");
    return command.substr(0, command.find(' '));
}

// The probe class's loader once the game has loaded it, waiting kProbeWait when it ships
// the class and has not loaded it yet.
jclass AwaitProbe(jvmtiEnv* jvmti, JNIEnv* env, const profile::Profile& p, const std::string& mainClass) {
    if (jclass probe = jni::LoadedClass(jvmti, env, p.probe)) return probe;
    jclass main = jni::LoadedClass(jvmti, env, mainClass);
    if (!main) throw std::runtime_error("the main class " + mainClass + " is not loaded");
    jobject loader = nullptr;
    jni::Jvmti(jvmti->GetClassLoader(main, &loader), "GetClassLoader(main class)");
    jclass loaderClass = env->FindClass("java/lang/ClassLoader");
    jmethodID getResource = env->GetMethodID(loaderClass, "getResource", "(Ljava/lang/String;)Ljava/net/URL;");
    std::string resource = p.probe;
    std::replace(resource.begin(), resource.end(), '.', '/');
    resource += ".class";
    jobject url = env->CallObjectMethod(loader, getResource, env->NewStringUTF(resource.c_str()));
    jni::Check(env, "looking for " + resource);
    if (!url)
        throw std::runtime_error("the game ships no class " + p.probe +
                                 ": this is an obfuscated build (Minecraft 1.21.11 and older), and only builds that "
                                 "keep Mojang's names (26.1 on) are supported");
    log::Line("discovery: %s is in the game, waiting for it to load", p.probe.c_str());
    const auto until = std::chrono::steady_clock::now() + kProbeWait;
    jclass probe = nullptr;
    while (!(probe = jni::LoadedClass(jvmti, env, p.probe))) {
        if (std::chrono::steady_clock::now() > until)
            throw std::runtime_error(p.probe + " did not load within " + std::to_string(kProbeWait.count()) + " s");
        std::this_thread::sleep_for(kProbePoll);
    }
    return probe;
}

// The class loader that loaded the probe class, once the game has loaded it.
jobject GameLoader(jvmtiEnv* jvmti, JNIEnv* env, const profile::Profile& p, const std::string& mainClass) {
    jclass probe = AwaitProbe(jvmti, env, p, mainClass);
    jobject loader = nullptr;
    jni::Jvmti(jvmti->GetClassLoader(probe, &loader), "GetClassLoader(probe)");
    if (!loader) throw std::runtime_error(p.probe + " is on the boot class path, which no game puts it on");
    return env->NewGlobalRef(loader);
}

// uht.java.Host from `jar`, in a URLClassLoader whose parent is the game's loader.
jclass LoadHostClass(JNIEnv* env, const fs::path& jar, jobject gameLoader) {
    jclass fileClass = jni::Need(env, env->FindClass("java/io/File"), "java.io.File");
    jmethodID fileNew = env->GetMethodID(fileClass, "<init>", "(Ljava/lang/String;)V");
    jmethodID toUri = env->GetMethodID(fileClass, "toURI", "()Ljava/net/URI;");
    jclass uriClass = env->FindClass("java/net/URI");
    jmethodID toUrl = env->GetMethodID(uriClass, "toURL", "()Ljava/net/URL;");
    jobject file = env->NewObject(fileClass, fileNew, jni::JavaString(env, jar.wstring()));
    jobject url = jni::Need(env, env->CallObjectMethod(env->CallObjectMethod(file, toUri), toUrl), "the host jar's URL");
    jclass urlClass = env->FindClass("java/net/URL");
    jobjectArray urls = env->NewObjectArray(1, urlClass, url);
    jclass ucl = env->FindClass("java/net/URLClassLoader");
    jmethodID uclNew = env->GetMethodID(ucl, "<init>", "([Ljava/net/URL;Ljava/lang/ClassLoader;)V");
    jobject loader = jni::Need(env, env->NewObject(ucl, uclNew, urls, gameLoader), "the host's URLClassLoader");
    jmethodID loadClass = env->GetMethodID(ucl, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    auto host = static_cast<jclass>(env->CallObjectMethod(loader, loadClass, env->NewStringUTF("uht.java.Host")));
    jni::Need(env, host, "loading uht.java.Host from " + Narrow(jar.wstring()));
    return static_cast<jclass>(env->NewGlobalRef(host));
}

// Puts the bridge jar on the boot class path, by the ANSI path the JVM opens it by, loads the
// host beside the game and registers its natives.
jclass LoadHost(jvmtiEnv* jvmti, JNIEnv* env, const fs::path& dir, jobject gameLoader) {
    const fs::path bridge = dir / L"host" / L"UniversalHeadTracking.Java.Bridge.jar";
    const fs::path hostJar = dir / L"host" / L"UniversalHeadTracking.Java.jar";
    if (!fs::is_regular_file(bridge) || !fs::is_regular_file(hostJar))
        throw std::runtime_error("the host jars are missing from " + Narrow((dir / L"host").wstring()));
    jni::Jvmti(jvmti->AddToBootstrapClassLoaderSearch(ansi::Path(bridge.wstring()).c_str()), "AddToBootstrapClassLoaderSearch");
    jclass host = LoadHostClass(env, hostJar, gameLoader);

    const JNINativeMethod natives[] = {
        {const_cast<char*>("frame"), const_cast<char*>("([D[D[D)Z"), reinterpret_cast<void*>(&Frame)},
        {const_cast<char*>("log"), const_cast<char*>("(Ljava/lang/String;)V"), reinterpret_cast<void*>(&Log)},
    };
    if (env->RegisterNatives(host, natives, static_cast<jint>(std::size(natives))) != JNI_OK)
        jni::Check(env, "RegisterNatives on uht.java.Host");
    return host;
}

// Host.start resolves every name the profile gives; then Host.targets names the classes to patch.
std::vector<jclass> StartHost(JNIEnv* env, jclass host, jobject gameLoader, const profile::Profile& p, const gates::Set& gates) {
    jmethodID start = jni::Need(env, env->GetStaticMethodID(host, "start",
                                                             "(Ljava/lang/ClassLoader;[Ljava/lang/String;[Ljava/lang/String;"
                                                             "Ljava/lang/String;[Ljava/lang/String;)V"),
                                "Host.start");
    env->CallStaticVoidMethod(host, start, gameLoader, jni::Strings(env, host_keys::Flatten(p.roots)), jni::Strings(env, gates.paths),
                              env->NewStringUTF(p.module.c_str()), jni::Strings(env, host_keys::ForModule(p)));
    if (std::string e = jni::TakeException(env); !e.empty())
        throw std::runtime_error("the game does not match the profile, so nothing is patched: " + e);

    jmethodID targetsId = jni::Need(env, env->GetStaticMethodID(host, "targets", "()[Ljava/lang/Class;"), "Host.targets");
    auto targetArray = jni::Need(env, static_cast<jobjectArray>(env->CallStaticObjectMethod(host, targetsId)), "Host.targets()");
    std::vector<jclass> targets;
    for (jsize i = 0; i < env->GetArrayLength(targetArray); ++i)
        targets.push_back(static_cast<jclass>(env->NewGlobalRef(env->GetObjectArrayElement(targetArray, i))));
    return targets;
}

// The pipeline every native backend runs.
view::Trackers& StartPipeline(const Config& config, Live& live) {
    static view::Trackers trackers(config);
    const profile::Profile& p = live.profile;
    view::SetTrackingEnabled(config.enable_on_startup);
    view::SetWorldSpaceYaw(config.world_space_yaw);
    if (p.worldSpaceYaw) view::PinWorldSpaceYaw(*p.worldSpaceYaw);
    live.trackers = &trackers;
    live.applier = std::make_unique<view::PoseApplier>(trackers.Of(0));
    live.applier->SetZoomCompensation(p.zoom.enabled);
    live.applier->SetHorizonLean(p.position.horizon);
    return trackers;
}

void InstallHooks(JNIEnv* env, jclass host) {
    jmethodID install = jni::Need(env, env->GetStaticMethodID(host, "install", "()V"), "Host.install");
    env->CallStaticVoidMethod(host, install);
    jni::Check(env, "Host.install");
}

void LogFeatures(const profile::Profile& p) {
    // The host's one module, java.minecraft, moves the crosshair and turns the third person head itself.
    if (p.head.enabled) feature::On("head");
    else feature::Off("head", "the profile turns it off");
    feature::On("crosshair");
    feature::Off("light-follow", "the Java backend turns no light with the head");
    if (p.collision.enabled) feature::On("lean-collision");
    else feature::Off("lean-collision", "the profile turns it off, so a lean can go into blocks");
    if (p.zoom.enabled) feature::On("zoom");
    else feature::Off("zoom", "the profile turns zoom compensation off");
    feature::Off("ads", uht::profile::AdsOff(p, "the Java backend reads no aiming state"));
}

}  // namespace

void Run(JNIEnv* env, JavaVM* vm, const fs::path& dir) {
    const std::string mainClass = MainClass(env);
    log::Line("discovery: Java %s, main class %s", jni::SystemProperty(env, "java.version").c_str(), mainClass.c_str());

    auto live = std::make_unique<Live>();
    live->profile = profile::Load((dir / L"profiles").wstring(), mainClass);
    const profile::Profile& p = live->profile;
    log::Line("profile: %s (%s)", p.source.c_str(), p.name.c_str());
    const Config config = config::Load(dir.wstring(), uht::profile::Defaults(p));

    jvmtiEnv* jvmti = class_patch::TakeJvmti(vm);
    const auto started = std::chrono::steady_clock::now();
    jobject gameLoader = GameLoader(jvmti, env, p, mainClass);
    jclass host = LoadHost(jvmti, env, dir, gameLoader);
    live->gates = gates::Bind(p.gates);
    live->gateValues.resize(live->gates.paths.size());
    const std::vector<jclass> targets = StartHost(env, host, gameLoader, p, live->gates);

    view::Trackers& trackers = StartPipeline(config, *live);
    live->host = host;
    live->clip = jni::Need(env, env->GetStaticMethodID(host, "clip", "(DDDDDD)D"), "Host.clip");
    g_live = live.release();

    jmethodID transform = jni::Need(env, env->GetStaticMethodID(host, "transform", "(Ljava/lang/String;[B)[B"), "Host.transform");
    class_patch::Apply(jvmti, host, transform, targets);
    InstallHooks(env, host);

    hotkeys::Register(config, trackers, false);
    LogFeatures(p);
    log::Line("discovery: complete in %lld ms, %zu classes patched",
              static_cast<long long>(
                  std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count()),
              targets.size());
}

}  // namespace uht::java::host
