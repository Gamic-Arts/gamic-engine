// Android haptics: GamicActivity.haptic(int) (cmake/android/GamicActivity.java) plays a predefined vibration
// effect.
#include "platform/haptics.h"
#include <SDL3/SDL_system.h>
#include <jni.h>

namespace gamic {

void device_haptic(uint32_t kind)
{
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity)
    {
        return;
    }
    jclass activity_class = env->GetObjectClass(activity);
    jmethodID haptic_method = env->GetMethodID(activity_class, "haptic", "(I)V");
    if (haptic_method)
    {
        env->CallVoidMethod(activity, haptic_method, static_cast<jint>(kind > 2 ? 2 : kind));
    }
    if (env->ExceptionCheck())
    {
        env->ExceptionClear();
    }
    env->DeleteLocalRef(activity_class);
    env->DeleteLocalRef(activity);
}

} // namespace gamic
