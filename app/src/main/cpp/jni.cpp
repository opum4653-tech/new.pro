// ============================================================================
// PURE JNI BRIDGE (C++ ENGINE <-> KOTLIN UI)
// ============================================================================
#include <jni.h>
#include <cstddef>
#include <cstdint>
#include "state.hpp"
#include "memory.hpp"

static KpmClient g_jniKpm;

extern "C" {

JNIEXPORT jint JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeTestKpm(JNIEnv* env, jclass clazz) {
    (void)env; (void)clazz;
    bool phys = false;
    bool ok = g_jniKpm.test_connection(phys);
    if (g_hub.serviceAlive.load(std::memory_order_relaxed)) {
        ok = true;
        phys = true;
    }
    return (ok ? 1 : 0) | (phys ? 2 : 0);
}

JNIEXPORT jboolean JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeIsServiceAlive(JNIEnv* env, jclass clazz) {
    (void)env; (void)clazz;
    return g_hub.serviceAlive.load(std::memory_order_relaxed) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeIsDaemonAlive(JNIEnv* env, jclass clazz) {
    (void)env; (void)clazz;
    return g_hub.serviceAlive.load(std::memory_order_relaxed) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeGetPid(
        JNIEnv* env, jclass clazz, jstring pkg) {
    (void)clazz;
    if (!pkg) return -1;
    const char* cstr = env->GetStringUTFChars(pkg, nullptr);
    if (!cstr) return -1;
    int pid = g_jniKpm.get_pid_kpm(cstr);
    env->ReleaseStringUTFChars(pkg, cstr);
    return static_cast<jint>(pid);
}

JNIEXPORT jint JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeReadInt(
        JNIEnv* env, jclass clazz, jint pid, jlong addr) {
    (void)env; (void)clazz;
    return static_cast<jint>(g_jniKpm.rpm<int32_t>(pid, static_cast<uint64_t>(addr)));
}

JNIEXPORT jlong JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeReadLong(
        JNIEnv* env, jclass clazz, jint pid, jlong addr) {
    (void)env; (void)clazz;
    return static_cast<jlong>(g_jniKpm.rpm<uint64_t>(pid, static_cast<uint64_t>(addr)));
}

JNIEXPORT jboolean JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeInit(
        JNIEnv* env, jclass clazz, jobject espOverlayView) {
    (void)clazz;
    JavaVM* jvm = nullptr;
    if (env->GetJavaVM(&jvm) != JNI_OK || !jvm) return JNI_FALSE;
    engine_set_callbacks(jvm, espOverlayView);
    engine_start();
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeShutdown(JNIEnv* env, jclass clazz) {
    (void)env; (void)clazz;
    engine_stop();
}

JNIEXPORT void JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeSetTarget(
        JNIEnv* env, jclass clazz, jint pid, jlong il2cppBase) {
    (void)env; (void)clazz;
    engine_set_target(static_cast<int>(pid), static_cast<uint64_t>(il2cppBase));
}

JNIEXPORT jobject JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeGetSlotBuffer(
        JNIEnv* env, jclass clazz, jint slot) {
    (void)clazz;
    if (slot < 0 || slot >= kNumSlots) return nullptr;
    return env->NewDirectByteBuffer(&g_hub.slots[slot], sizeof(SharedFrame));
}

JNIEXPORT jobject JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeGetVmBuffer(
        JNIEnv* env, jclass clazz, jint slot) {
    (void)clazz;
    if (slot < 0 || slot >= kNumSlots) return nullptr;
    return env->NewDirectByteBuffer(&g_hub.liveVm[slot][0], sizeof(float) * 16);
}

JNIEXPORT jint JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeGetActiveSlot(JNIEnv* env, jclass clazz) {
    (void)env; (void)clazz;
    return static_cast<jint>(g_hub.activeSlot.load(std::memory_order_acquire));
}

JNIEXPORT jint JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeGetActiveVmSlot(JNIEnv* env, jclass clazz) {
    (void)env; (void)clazz;
    return static_cast<jint>(g_hub.activeVmSlot.load(std::memory_order_acquire));
}

JNIEXPORT void JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeSetScreenSize(
        JNIEnv* env, jclass clazz, jint w, jint h) {
    (void)env; (void)clazz;
    g_hub.cfg.screenW.store(static_cast<int>(w), std::memory_order_relaxed);
    g_hub.cfg.screenH.store(static_cast<int>(h), std::memory_order_relaxed);
}

JNIEXPORT void JNICALL
Java_com_google_android_ext_syshelper_NativeEngine_nativeSetConfig(
        JNIEnv* env, jclass clazz,
        jboolean espActive, jboolean needHp, jboolean needKnocked, jboolean needName,
        jboolean aimEnabled, jfloat aimFov, jfloat aimSmooth,
        jint aimTrigger, jint aimBone, jboolean aimIgnoreKnocked, jboolean aimIgnoreBots,
        jfloat aimMaxDist) {
    (void)env; (void)clazz;
    g_hub.cfg.espActive.store(espActive == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.needHp.store(needHp == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.needKnocked.store(needKnocked == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.needName.store(needName == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.aimEnabled.store(aimEnabled == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.aimFov.store(aimFov, std::memory_order_relaxed);
    g_hub.cfg.aimSmooth.store(aimSmooth, std::memory_order_relaxed);
    g_hub.cfg.aimTrigger.store(aimTrigger, std::memory_order_relaxed);
    g_hub.cfg.aimBone.store(aimBone, std::memory_order_relaxed);
    g_hub.cfg.aimIgnoreKnocked.store(aimIgnoreKnocked == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.aimIgnoreBots.store(aimIgnoreBots == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.aimMaxDist.store(aimMaxDist, std::memory_order_relaxed);
}

} // extern "C"
