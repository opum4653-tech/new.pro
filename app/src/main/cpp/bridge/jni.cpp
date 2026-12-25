// ============================================================================
// PURE JNI BRIDGE (C++ SHARED MMAP OBSERVER <-> KOTLIN UI)
// ============================================================================
#include <jni.h>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <sys/prctl.h>
#include <thread>
#include <unistd.h>
#include "state.hpp"
#include "memory.hpp"

static KpmClient             g_jniMem;

static inline uint64_t steady_ms() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

static inline bool is_service_live() {
    if (!g_hub.serviceAlive.load(std::memory_order_acquire)) return false;
    uint64_t hb = g_hub.lastHeartbeat.load(std::memory_order_acquire);
    uint64_t now = steady_ms();
    if (hb == 0 || (now > hb && (now - hb) > 2500ULL)) {
        return false;
    }
    return true;
}
static std::atomic<bool>     g_uiRunning{false};
static std::thread           g_uiThread;
static std::mutex            g_uiMutex;
static JavaVM*               g_uiJvm = nullptr;
static jobject               g_uiEspRef = nullptr;
static jmethodID             g_uiTickMid = nullptr;

static void stop_ui_observer() {
    if (g_uiRunning.exchange(false)) {
        if (g_uiThread.joinable()) {
            g_uiThread.join();
        }
    }
    std::lock_guard<std::mutex> lk(g_uiMutex);
    if (g_uiEspRef && g_uiJvm) {
        JNIEnv* env = nullptr;
        if (g_uiJvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK && env) {
            env->DeleteGlobalRef(g_uiEspRef);
        }
    }
    g_uiEspRef = nullptr;
    g_uiTickMid = nullptr;
}

static void ui_tick_loop() {
    prctl(PR_SET_NAME, "Binder:ui", 0, 0, 0);
    JNIEnv* env = nullptr;
    bool attached = false;
    {
        std::lock_guard<std::mutex> lk(g_uiMutex);
        if (g_uiJvm && g_uiJvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
            if (g_uiJvm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
                attached = true;
            }
        }
    }

    int lastSlot = -1;
    int lastVmSlot = -1;
    uint32_t lastSeq = 0;

    while (g_uiRunning.load(std::memory_order_relaxed)) {
        int curSlot = g_hub.activeSlot.load(std::memory_order_acquire);
        int curVmSlot = g_hub.activeVmSlot.load(std::memory_order_acquire);
        uint32_t curSeq = (curSlot >= 0 && curSlot < kNumSlots) ? g_hub.slots[curSlot].seq : 0;

        bool changed = (curSlot != lastSlot) || (curVmSlot != lastVmSlot) || (curSeq != lastSeq);
        if (changed) {
            lastSlot = curSlot;
            lastVmSlot = curVmSlot;
            lastSeq = curSeq;
            if (env) {
                std::lock_guard<std::mutex> lk(g_uiMutex);
                if (g_uiEspRef && g_uiTickMid) {
                    env->CallVoidMethod(g_uiEspRef, g_uiTickMid);
                    if (env->ExceptionCheck()) env->ExceptionClear();
                }
            }
            usleep(4000);
        } else {
            usleep(8000);
        }
    }

    if (attached && g_uiJvm) {
        g_uiJvm->DetachCurrentThread();
    }
}

extern "C" {

JNIEXPORT jboolean JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeInitShm(
        JNIEnv* env, jclass clazz, jstring shmPath) {
    (void)clazz;
    if (!shmPath) return JNI_FALSE;
    const char* cstr = env->GetStringUTFChars(shmPath, nullptr);
    if (!cstr) return JNI_FALSE;
    SharedHub* hub = get_hub(cstr);
    env->ReleaseStringUTFChars(shmPath, cstr);
    if (!hub) return JNI_FALSE;
    if (!is_service_live()) {
        hub->serviceAlive.store(false, std::memory_order_release);
    }
    return JNI_TRUE;
}

JNIEXPORT jint JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeTestKpm(JNIEnv* env, jclass clazz) {
    (void)env; (void)clazz;
    if (is_service_live()) {
        return 3; // Bit 1 (Engine OK) | Bit 2 (Root UID 0 OK)
    }
    return 0;
}

JNIEXPORT jboolean JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeIsServiceAlive(JNIEnv* env, jclass clazz) {
    (void)env; (void)clazz;
    return is_service_live() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeIsDaemonAlive(JNIEnv* env, jclass clazz) {
    (void)env; (void)clazz;
    return is_service_live() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeIsHubCompatible(JNIEnv* env, jclass clazz) {
    (void)env; (void)clazz;
    return (g_hub.hubMagic.load(std::memory_order_acquire) == kHubMagic) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeGetServicePid(JNIEnv* env, jclass clazz) {
    (void)env; (void)clazz;
    return static_cast<jint>(g_hub.servicePid.load(std::memory_order_acquire));
}

JNIEXPORT jint JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeGetPid(
        JNIEnv* env, jclass clazz, jstring pkg) {
    (void)clazz;
    if (!pkg) return -1;
    const char* cstr = env->GetStringUTFChars(pkg, nullptr);
    if (!cstr) return -1;
    int pid = g_jniMem.get_pid_kpm(cstr);
    env->ReleaseStringUTFChars(pkg, cstr);
    return static_cast<jint>(pid);
}

JNIEXPORT jint JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeReadInt(
        JNIEnv* env, jclass clazz, jint pid, jlong addr) {
    (void)env; (void)clazz;
    return static_cast<jint>(g_jniMem.rpm<int32_t>(pid, static_cast<uint64_t>(addr)));
}

JNIEXPORT jlong JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeReadLong(
        JNIEnv* env, jclass clazz, jint pid, jlong addr) {
    (void)env; (void)clazz;
    return static_cast<jlong>(g_jniMem.rpm<uint64_t>(pid, static_cast<uint64_t>(addr)));
}

JNIEXPORT jboolean JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeInit(
        JNIEnv* env, jclass clazz, jobject espOverlayView) {
    (void)clazz;
    prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
    stop_ui_observer();

    JavaVM* jvm = nullptr;
    if (env->GetJavaVM(&jvm) != JNI_OK || !jvm) return JNI_FALSE;

    {
        std::lock_guard<std::mutex> lk(g_uiMutex);
        g_uiJvm = jvm;
        if (espOverlayView) {
            g_uiEspRef = env->NewGlobalRef(espOverlayView);
            jclass cls = env->GetObjectClass(g_uiEspRef);
            if (cls) {
                g_uiTickMid = env->GetMethodID(cls, "onEngineTick", "()V");
                if (env->ExceptionCheck()) {
                    env->ExceptionClear();
                    g_uiTickMid = nullptr;
                }
                env->DeleteLocalRef(cls);
            }
        }
    }

    g_uiRunning.store(true, std::memory_order_release);
    g_uiThread = std::thread(ui_tick_loop);
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeShutdown(JNIEnv* env, jclass clazz) {
    (void)env; (void)clazz;
    stop_ui_observer();
}

JNIEXPORT void JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeSetTarget(
        JNIEnv* env, jclass clazz, jint pid, jlong il2cppBase) {
    (void)env; (void)clazz;
    g_hub.targetPid.store(static_cast<int>(pid), std::memory_order_relaxed);
    g_hub.targetBase.store(static_cast<uint64_t>(il2cppBase), std::memory_order_relaxed);
}

JNIEXPORT jobject JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeGetSlotBuffer(
        JNIEnv* env, jclass clazz, jint slot) {
    (void)clazz;
    if (slot < 0 || slot >= kNumSlots) return nullptr;
    return env->NewDirectByteBuffer(&g_hub.slots[slot], sizeof(SharedFrame));
}

JNIEXPORT jobject JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeGetVmBuffer(
        JNIEnv* env, jclass clazz, jint slot) {
    (void)clazz;
    if (slot < 0 || slot >= kNumSlots) return nullptr;
    return env->NewDirectByteBuffer(&g_hub.liveVm[slot][0], sizeof(float) * 16);
}

JNIEXPORT jint JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeGetActiveSlot(JNIEnv* env, jclass clazz) {
    (void)env; (void)clazz;
    return static_cast<jint>(g_hub.activeSlot.load(std::memory_order_acquire));
}

JNIEXPORT jint JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeGetActiveVmSlot(JNIEnv* env, jclass clazz) {
    (void)env; (void)clazz;
    return static_cast<jint>(g_hub.activeVmSlot.load(std::memory_order_acquire));
}

JNIEXPORT void JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeSetScreenSize(
        JNIEnv* env, jclass clazz, jint w, jint h) {
    (void)env; (void)clazz;
    g_hub.cfg.screenW.store(static_cast<int>(w), std::memory_order_relaxed);
    g_hub.cfg.screenH.store(static_cast<int>(h), std::memory_order_relaxed);
}

JNIEXPORT void JNICALL
Java_com_google_android_helper_services_NativeEngine_nativeSetConfig(
        JNIEnv* env, jclass clazz,
        jboolean espActive, jboolean needHp, jboolean needKnocked, jboolean needName,
        jboolean aimEnabled, jboolean aimSafeMode, jfloat aimFov, jfloat aimSmooth,
        jint aimTrigger, jint aimBone, jboolean aimIgnoreKnocked, jboolean aimIgnoreBots,
        jfloat aimMaxDist, jfloat espMaxDist) {
    (void)env; (void)clazz;
    g_hub.cfg.espActive.store(espActive == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.needHp.store(needHp == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.needKnocked.store(needKnocked == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.needName.store(needName == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.aimEnabled.store(aimEnabled == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.aimSafeMode.store(aimSafeMode == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.aimFov.store(aimFov, std::memory_order_relaxed);
    g_hub.cfg.aimSmooth.store(aimSmooth, std::memory_order_relaxed);
    g_hub.cfg.aimTrigger.store(aimTrigger, std::memory_order_relaxed);
    g_hub.cfg.aimBone.store(aimBone, std::memory_order_relaxed);
    g_hub.cfg.aimIgnoreKnocked.store(aimIgnoreKnocked == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.aimIgnoreBots.store(aimIgnoreBots == JNI_TRUE, std::memory_order_relaxed);
    g_hub.cfg.aimMaxDist.store(aimMaxDist, std::memory_order_relaxed);
    g_hub.espMaxDist.store(espMaxDist, std::memory_order_relaxed);
}

} // extern "C"
