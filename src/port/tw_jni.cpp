#include <jni.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <android/bitmap.h>
#include <android/log.h>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <string>
#include <vector>
#include <zlib.h>

#include "tw_platform.h"

namespace {
static JavaVM *g_jvm = nullptr;
static jclass g_activity = nullptr;   /* MainActivity; native threads cannot look it up */
std::string jstr(JNIEnv *env, jstring s) {
    if (!s) return "";
    const char *c = env->GetStringUTFChars(s, nullptr);
    std::string out = c ? c : "";
    if (c) env->ReleaseStringUTFChars(s, c);
    return out;
}
}

extern "C" JNIEnv *tw_get_jni_env(void) {
    if (!g_jvm) return nullptr;
    JNIEnv *env = nullptr;
    if (g_jvm->GetEnv((void **)&env, JNI_VERSION_1_6) != JNI_OK) {
        if (g_jvm->AttachCurrentThread(&env, nullptr) != JNI_OK) return nullptr;
        /* ART aborts if an attached thread exits without detaching. */
        static thread_local struct Detach { ~Detach() { g_jvm->DetachCurrentThread(); } } detach;
        (void)detach;
    }
    return env;
}

namespace {
static uint32_t tw_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static int tw_paeth(int a, int b, int c) {
    int p = a + b - c;
    int pa = abs(p - a);
    int pb = abs(p - b);
    int pc = abs(p - c);
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}
static bool tw_read_file_bytes(const char *path, std::vector<uint8_t> &out) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 0) { fclose(f); return false; }
    fseek(f, 0, SEEK_SET);
    out.resize((size_t)sz);
    size_t got = fread(out.data(), 1, out.size(), f);
    fclose(f);
    return got == out.size();
}
static int tw_decode_cgbi_png(const std::vector<uint8_t> &data, int *width, int *height, void **rgba_pixels) {
    if (data.size() < 8 || memcmp(data.data(), "\x89PNG\r\n\x1a\n", 8) != 0) return 0;
    size_t off = 8;
    uint32_t w = 0, h = 0;
    int bitDepth = 0, colorType = 0;
    bool hasCgbi = false;
    std::vector<uint8_t> idat;
    while (off + 8 <= data.size()) {
        uint32_t len = tw_be32(&data[off]);
        const uint8_t *type = &data[off + 4];
        if (off + 12 + len > data.size()) return 0;
        const uint8_t *body = &data[off + 8];
        if (memcmp(type, "CgBI", 4) == 0) hasCgbi = true;
        if (memcmp(type, "IHDR", 4) == 0 && len >= 10) {
            w = tw_be32(body);
            h = tw_be32(body + 4);
            bitDepth = body[8];
            colorType = body[9];
        }
        if (memcmp(type, "IDAT", 4) == 0) idat.insert(idat.end(), body, body + len);
        if (memcmp(type, "IEND", 4) == 0) break;
        off += 12 + len;
    }
    if (!hasCgbi || colorType != 6 || bitDepth != 8 || w == 0 || h == 0 || idat.empty()) return 0;
    const size_t stride = (size_t)w * 4;
    const size_t expected = (size_t)h * (stride + 1);
    std::vector<uint8_t> raw(expected);
    z_stream zs{};
    zs.next_in = idat.data();
    zs.avail_in = (uInt)idat.size();
    zs.next_out = raw.data();
    zs.avail_out = (uInt)expected;
    if (inflateInit2(&zs, -15) != Z_OK) return 0;
    int rc = inflate(&zs, Z_FINISH);
    inflateEnd(&zs);
    if (rc != Z_STREAM_END) return 0;
    std::vector<uint8_t> prev(stride, 0);
    std::vector<uint8_t> out((size_t)w * h * 4);
    size_t p = 0;
    for (uint32_t y = 0; y < h; ++y) {
        uint8_t filter = raw[p++];
        uint8_t *line = &raw[p];
        p += stride;
        if (filter == 1) {
            for (size_t i = 4; i < stride; ++i) line[i] = (uint8_t)(line[i] + line[i - 4]);
        } else if (filter == 2) {
            for (size_t i = 0; i < stride; ++i) line[i] = (uint8_t)(line[i] + prev[i]);
        } else if (filter == 3) {
            for (size_t i = 0; i < stride; ++i) {
                int left = (i >= 4) ? line[i - 4] : 0;
                line[i] = (uint8_t)(line[i] + ((left + prev[i]) / 2));
            }
        } else if (filter == 4) {
            for (size_t i = 0; i < stride; ++i) {
                int left = (i >= 4) ? line[i - 4] : 0;
                int ul = (i >= 4) ? prev[i - 4] : 0;
                line[i] = (uint8_t)(line[i] + tw_paeth(left, prev[i], ul));
            }
        } else if (filter != 0) {
            return 0;
        }
        uint8_t *dst = &out[(size_t)y * stride];
        for (size_t x = 0; x < w; ++x) {
            const uint8_t *src = line + x * 4;
            dst[x * 4 + 0] = src[2];
            dst[x * 4 + 1] = src[1];
            dst[x * 4 + 2] = src[0];
            dst[x * 4 + 3] = src[3];
        }
        memcpy(prev.data(), line, stride);
    }
    void *pixels = malloc(out.size());
    if (!pixels) return 0;
    memcpy(pixels, out.data(), out.size());
    *width = (int)w;
    *height = (int)h;
    *rgba_pixels = pixels;
    return 1;
}
}

extern "C" int tw_decode_image_file(const char *path, int *width, int *height, void **rgba_pixels) {
    if (!path || !width || !height || !rgba_pixels) return 0;
    std::vector<uint8_t> bytes;
    if (tw_read_file_bytes(path, bytes) && bytes.size() >= 8 &&
        memcmp(bytes.data(), "\x89PNG\r\n\x1a\n", 8) == 0) {
        int w = 0, h = 0;
        void *pixels = nullptr;
        if (tw_decode_cgbi_png(bytes, &w, &h, &pixels)) {
            *width = w;
            *height = h;
            *rgba_pixels = pixels;
            return 1;
        }
    }
    JNIEnv *env = tw_get_jni_env();
    if (!env) return 0;
    jclass bf_cls = env->FindClass("android/graphics/BitmapFactory");
    if (!bf_cls) return 0;
    jmethodID mid = env->GetStaticMethodID(bf_cls, "decodeFile", "(Ljava/lang/String;)Landroid/graphics/Bitmap;");
    if (!mid) { env->DeleteLocalRef(bf_cls); return 0; }
    jstring jpath = env->NewStringUTF(path);
    jobject bmp = env->CallStaticObjectMethod(bf_cls, mid, jpath);
    env->DeleteLocalRef(jpath);
    env->DeleteLocalRef(bf_cls);
    if (!bmp) {
        __android_log_print(ANDROID_LOG_ERROR, "TW_IMG", "decodeFile failed: %s", path);
        return 0;
    }
    AndroidBitmapInfo info;
    if (AndroidBitmap_getInfo(env, bmp, &info) != 0) { env->DeleteLocalRef(bmp); return 0; }
    void *addr = nullptr;
    if (AndroidBitmap_lockPixels(env, bmp, &addr) != 0 || !addr) { env->DeleteLocalRef(bmp); return 0; }
    uint32_t w = info.width;
    uint32_t h = info.height;
    uint32_t *out = (uint32_t *)malloc((size_t)w * (size_t)h * 4ULL);
    if (!out) { AndroidBitmap_unlockPixels(env, bmp); env->DeleteLocalRef(bmp); return 0; }
    if (info.format == ANDROID_BITMAP_FORMAT_RGBA_8888) {
        for (uint32_t y = 0; y < h; ++y) memcpy(out + (size_t)y * w, (const uint8_t *)addr + (size_t)y * info.stride, (size_t)w * 4);
    } else if (info.format == ANDROID_BITMAP_FORMAT_RGB_565) {
        const uint16_t *src = (const uint16_t *)addr;
        for (uint32_t i = 0; i < w * h; ++i) {
            uint16_t v = src[i];
            uint32_t r = ((v >> 11) & 0x1F) * 255 / 31;
            uint32_t g = ((v >> 5) & 0x3F) * 255 / 63;
            uint32_t b = (v & 0x1F) * 255 / 31;
            out[i] = r | (g << 8) | (b << 16) | (0xFFU << 24);
        }
    } else {
        AndroidBitmap_unlockPixels(env, bmp);
        env->DeleteLocalRef(bmp);
        free(out);
        return 0;
    }
    AndroidBitmap_unlockPixels(env, bmp);
    env->DeleteLocalRef(bmp);
    *width = (int)w;
    *height = (int)h;
    *rgba_pixels = out;
    return 1;
}

/* ---------------------------------------------------------------- calls into MainActivity */

namespace {
void call_java(const char *name, const char *sig, ...) {
    JNIEnv *env = tw_get_jni_env();
    if (!env || !g_activity) return;
    jmethodID m = env->GetStaticMethodID(g_activity, name, sig);
    va_list ap;
    va_start(ap, sig);
    if (m) env->CallStaticVoidMethodV(g_activity, m, ap);
    va_end(ap);
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
}
}

extern "C" void tw_java_show_alert(const char *title, const char *message, const char *const *buttons, int count) {
    JNIEnv *env = tw_get_jni_env();
    if (!env || env->PushLocalFrame(16 + count) != 0) return;
    jobjectArray names = env->NewObjectArray(count, env->FindClass("java/lang/String"), nullptr);
    for (int i = 0; i < count; ++i) env->SetObjectArrayElement(names, i, env->NewStringUTF(buttons[i]));
    call_java("showAlert", "(Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;)V",
              env->NewStringUTF(title), env->NewStringUTF(message), names);
    env->PopLocalFrame(nullptr);
}
extern "C" void tw_java_begin_text(const char *text) {
    JNIEnv *env = tw_get_jni_env();
    if (!env || env->PushLocalFrame(8) != 0) return;
    call_java("beginText", "(Ljava/lang/String;)V", env->NewStringUTF(text));
    env->PopLocalFrame(nullptr);
}
extern "C" void tw_java_start_failed(void) { call_java("startFailed", "()V"); }
extern "C" void tw_java_end_text(void) { call_java("endText", "()V"); }
extern "C" int tw_java_other_audio_playing(void) {
    JNIEnv *env = tw_get_jni_env();
    if (!env || !g_activity) return 0;
    jmethodID m = env->GetStaticMethodID(g_activity, "isOtherAudioPlaying", "()Z");
    int playing = m ? env->CallStaticBooleanMethod(g_activity, m) : 0;
    if (env->ExceptionCheck()) { env->ExceptionClear(); return 0; }
    return playing;
}

/* ---------------------------------------------------------------- calls from MainActivity */

extern "C" JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *) {
    g_jvm = vm;
    JNIEnv *env = nullptr;
    if (vm->GetEnv((void **)&env, JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass c = env->FindClass("io/github/wmehanna/twapkloader/MainActivity");
    if (!c) return JNI_ERR;
    g_activity = (jclass)env->NewGlobalRef(c);
    return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_wmehanna_twapkloader_MainActivity_nativeStart(JNIEnv *env, jclass, jobject surface, jstring root, jstring macho,
                                                           jstring language, jboolean tablet, jint left, jint top, jint right, jint bottom) {
    ANativeWindow *window = ANativeWindow_fromSurface(env, surface);
    if (!window) return;
    setenv("TW_LANG", jstr(env, language).c_str(), 1);
    TwConfig config = {tablet, (float)left, (float)top, (float)right, (float)bottom};
    tw_start(jstr(env, root).c_str(), jstr(env, macho).c_str(), &config, window);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_wmehanna_twapkloader_MainActivity_nativeEvent(JNIEnv *env, jclass, jint type, jint id, jfloat x, jfloat y,
                                                           jstring text, jint waitMs) {
    tw_post_event(type, id, x, y, nullptr, text ? jstr(env, text).c_str() : nullptr, waitMs);
}
