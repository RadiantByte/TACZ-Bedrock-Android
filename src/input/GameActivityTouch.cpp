#include "GameActivityTouch.hpp"
#include "TouchGesture.hpp"

#include <atomic>
#include <mutex>

#include <pl/memory/Hook.hpp>

namespace tacz::android {
namespace {

using NativeTouch = jboolean (*)(JNIEnv*, jobject, jlong, jobject, jint, jint, jint, jint, jint,
                                 jlong, jlong, jint, jint, jint, jint, jint, jint, jfloat, jfloat);

constexpr jint kSourceTouchscreen = 0x1002;
std::mutex gMutex;
std::atomic<bool> gInstalled{false};
void* gTarget = nullptr;
NativeTouch gOriginal = nullptr;
GameActivityTouch::Handler gHandler = nullptr;
touch::Gesture gGesture;

struct ScopedEnv {
    JavaVM* vm;
    JNIEnv* env = nullptr;
    bool attached = false;

    explicit ScopedEnv(JavaVM* javaVm) : vm(javaVm) {
        if (vm && vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_EDETACHED)
            attached = vm->AttachCurrentThread(&env, nullptr) == JNI_OK;
    }

    ~ScopedEnv() { if (attached) vm->DetachCurrentThread(); }
};

struct MotionApi {
    jclass motion = nullptr;
    jobjectArray properties = nullptr;
    jobjectArray coordinates = nullptr;
    std::array<jobject, touch::MaxPointers> propertyObjects{};
    std::array<jobject, touch::MaxPointers> coordinateObjects{};
    jmethodID pointerId = nullptr, x = nullptr, y = nullptr;
    jmethodID getProperties = nullptr, getCoordinates = nullptr, obtain = nullptr, recycle = nullptr;

    bool init(JNIEnv* env) {
        if (env->PushLocalFrame(16) != JNI_OK) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            return false;
        }
        jclass localMotion = env->FindClass("android/view/MotionEvent");
        jclass props = localMotion ? env->FindClass("android/view/MotionEvent$PointerProperties") : nullptr;
        jclass coords = props ? env->FindClass("android/view/MotionEvent$PointerCoords") : nullptr;

        bool ok = coords != nullptr;
        if (ok) {
            pointerId = env->GetMethodID(localMotion, "getPointerId", "(I)I");
            x = env->GetMethodID(localMotion, "getX", "(I)F");
            y = env->GetMethodID(localMotion, "getY", "(I)F");
            getProperties = env->GetMethodID(localMotion, "getPointerProperties",
                                             "(ILandroid/view/MotionEvent$PointerProperties;)V");
            getCoordinates = env->GetMethodID(localMotion, "getPointerCoords",
                                              "(ILandroid/view/MotionEvent$PointerCoords;)V");
            obtain = env->GetStaticMethodID(localMotion, "obtain",
                "(JJII[Landroid/view/MotionEvent$PointerProperties;[Landroid/view/MotionEvent$PointerCoords;"
                "IIFFIIII)Landroid/view/MotionEvent;");
            recycle = env->GetMethodID(localMotion, "recycle", "()V");
            const jmethodID propsCtor = env->GetMethodID(props, "<init>", "()V");
            const jmethodID coordsCtor = env->GetMethodID(coords, "<init>", "()V");
            ok = !env->ExceptionCheck() && pointerId && x && y && getProperties &&
                 getCoordinates && obtain && recycle && propsCtor && coordsCtor;

            if (ok) {
                motion = static_cast<jclass>(env->NewGlobalRef(localMotion));
                jobjectArray localProps = motion ? env->NewObjectArray(touch::MaxPointers, props, nullptr) : nullptr;
                jobjectArray localCoords = localProps ? env->NewObjectArray(touch::MaxPointers, coords, nullptr) : nullptr;
                properties = localCoords ? static_cast<jobjectArray>(env->NewGlobalRef(localProps)) : nullptr;
                coordinates = properties ? static_cast<jobjectArray>(env->NewGlobalRef(localCoords)) : nullptr;
                ok = coordinates != nullptr;
            }

            for (int i = 0; ok && i < touch::MaxPointers; ++i) {
                jobject prop = env->NewObject(props, propsCtor);
                const bool propsReady = !env->ExceptionCheck() && prop;
                jobject coord = propsReady ? env->NewObject(coords, coordsCtor) : nullptr;
                if (!env->ExceptionCheck() && coord) {
                    propertyObjects[i] = env->NewGlobalRef(prop);
                    coordinateObjects[i] = propertyObjects[i] ? env->NewGlobalRef(coord) : nullptr;
                    if (coordinateObjects[i]) {
                        env->SetObjectArrayElement(properties, i, prop);
                        if (!env->ExceptionCheck()) env->SetObjectArrayElement(coordinates, i, coord);
                    }
                }
                if (coord) env->DeleteLocalRef(coord);
                if (prop) env->DeleteLocalRef(prop);
                ok = coordinateObjects[i] && !env->ExceptionCheck();
            }
        }

        if (env->ExceptionCheck()) env->ExceptionClear();
        env->PopLocalFrame(nullptr);
        if (!ok) clear(env);
        return ok;
    }

    void clear(JNIEnv* env) {
        for (jobject obj : propertyObjects) if (obj) env->DeleteGlobalRef(obj);
        for (jobject obj : coordinateObjects) if (obj) env->DeleteGlobalRef(obj);
        if (properties) env->DeleteGlobalRef(properties);
        if (coordinates) env->DeleteGlobalRef(coordinates);
        if (motion) env->DeleteGlobalRef(motion);
        *this = {};
    }
};

MotionApi gMotion;

jboolean dispatchMotion(JNIEnv* env, jobject activity, jlong handle, jobject event,
                        jint count, jint history, jint device, jint source, jint action,
                        jlong time, jlong downTime, jint flags, jint meta, jint actionButton,
                        jint buttons, jint classification, jint edge, jfloat xPrecision, jfloat yPrecision) {
    std::lock_guard lock(gMutex);
    if (!gOriginal) return JNI_FALSE;

    auto forward = [&](jobject motion, jint pointers, jint historySize, jint routedAction, jlong routedDown) {
        return gOriginal(env, activity, handle, motion, pointers, historySize, device, source, routedAction,
                         time, routedDown, flags, meta, actionButton, buttons, classification, edge,
                         xPrecision, yPrecision);
    };

    const int masked = action & 0xFF;
    const int changed = action >> touch::IndexShift;
    if (!gHandler || !event || (source & kSourceTouchscreen) != kSourceTouchscreen ||
        masked > touch::PointerUp || masked == 4 || count <= 0 || count > touch::MaxPointers ||
        changed < 0 || changed >= count) {
        return forward(event, count, history, action, downTime);
    }

    const auto jniFailed = [env] {
        if (!env->ExceptionCheck()) return false;
        env->ExceptionClear();
        return true;
    };
    std::array<int, touch::MaxPointers> ids{};
    for (int i = 0; i < count; ++i) {
        ids[i] = env->CallIntMethod(event, gMotion.pointerId, i);
        if (jniFailed()) return forward(event, count, history, action, downTime);
    }
    const auto invoke = [&](int index) {
        const float px = env->CallFloatMethod(event, gMotion.x, index);
        if (jniFailed()) return false;
        const float py = env->CallFloatMethod(event, gMotion.y, index);
        return !jniFailed() && gHandler(masked, ids[index], px, py);
    };

    bool claimed = false;
    if (masked == touch::Move) {
        for (int i = 0; i < count; ++i) invoke(i);
    } else {
        claimed = invoke(changed);
    }

    const auto routed = gGesture.route(action, std::span(ids.data(), count), claimed, downTime, time);
    if (!routed.forward) return JNI_TRUE;
    if (routed.count == count && routed.action == action && routed.downTime == downTime)
        return forward(event, count, history, action, downTime);

    for (int i = 0; i < routed.count; ++i) {
        env->CallVoidMethod(event, gMotion.getProperties, routed.originalIndices[i], gMotion.propertyObjects[i]);
        if (jniFailed()) return JNI_TRUE;
        env->CallVoidMethod(event, gMotion.getCoordinates, routed.originalIndices[i], gMotion.coordinateObjects[i]);
        if (jniFailed()) return JNI_TRUE;
    }
    jobject filtered = env->CallStaticObjectMethod(gMotion.motion, gMotion.obtain, jlong(routed.downTime), time,
        routed.action, routed.count, gMotion.properties, gMotion.coordinates, meta, buttons, xPrecision,
        yPrecision, device, edge, source, flags);
    if (jniFailed() || !filtered) return JNI_TRUE;
    forward(filtered, routed.count, 0, routed.action, routed.downTime);
    if (!env->ExceptionCheck()) {
        env->CallVoidMethod(filtered, gMotion.recycle);
        jniFailed();
    }
    env->DeleteLocalRef(filtered);
    return JNI_TRUE;
}

}

bool GameActivityTouch::install(JavaVM* vm, void* target, Handler handler) {
    if (!target || !handler) return false;
    ScopedEnv jni(vm);
    if (!jni.env) return false;
    std::lock_guard lock(gMutex);
    if (gTarget) return true;
    if (!gMotion.init(jni.env)) return false;

    void* original = nullptr;
    if (pl::memory::hook(target, reinterpret_cast<void*>(&dispatchMotion), &original,
                         pl::memory::HookPriority::Normal) != 0 || !original) {
        gMotion.clear(jni.env);
        return false;
    }
    gHandler = handler;
    gOriginal = reinterpret_cast<NativeTouch>(original);
    gTarget = target;
    gInstalled.store(true, std::memory_order_release);
    return true;
}

bool GameActivityTouch::installed() {
    return gInstalled.load(std::memory_order_acquire);
}

void GameActivityTouch::remove(JavaVM* vm) {
    ScopedEnv jni(vm);
    std::lock_guard lock(gMutex);
    if (!gTarget) return;
    pl::memory::unhook(gTarget, reinterpret_cast<void*>(&dispatchMotion));
    gInstalled.store(false, std::memory_order_release);
    gTarget = nullptr;
    gOriginal = nullptr;
    gHandler = nullptr;
    gGesture = {};
    if (jni.env) gMotion.clear(jni.env);
}

}
