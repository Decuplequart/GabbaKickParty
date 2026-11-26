#include <jni.h>
#include <oboe/Oboe.h>

extern "C"
JNIEXPORT jstring JNICALL
Java_com_example_gabbakickparty_MainActivity_nativeTest(
        JNIEnv *env,
        jobject /* this */
) {
    const char *message = "Oboe connection succeeded";
    return env->NewStringUTF(message);
}