#pragma once

#include <jni.h>

namespace tacz::android {

class GameActivityTouch {
public:
    using Handler = bool (*)(int action, int pointerId, float x, float y);

    static bool install(JavaVM* vm, void* target, Handler handler);
    static bool installed();
    static void remove(JavaVM* vm);
};

}
