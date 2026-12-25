#ifndef TW_PLATFORM_H
#define TW_PLATFORM_H

#include <android/native_window.h>
#include <cstdint>
#include <jni.h>

extern "C" {

void *oh2_rt_autorelease_push(void);
void  oh2_rt_autorelease_pop(void *token);
void *oh2_rt_autorelease_add(void *obj);

/* ---- tw_main.cpp: events from the Android UI thread to the game thread ---- */
enum TwEventType {
    TW_EVENT_TOUCH_DOWN,
    TW_EVENT_TOUCH_MOVE,
    TW_EVENT_TOUCH_UP,
    TW_EVENT_TOUCH_CANCEL,
    TW_EVENT_SURFACE,       /* window == nullptr: surface is going away */
    TW_EVENT_RESUME,
    TW_EVENT_PAUSE,
    TW_EVENT_FOREGROUND,
    TW_EVENT_BACKGROUND,
    TW_EVENT_ALERT_BUTTON,  /* id = button index */
    TW_EVENT_TEXT_CHANGED,
    TW_EVENT_TEXT_DONE,
};
struct TwConfig {
    int   tablet;           /* use the iPad layout */
    float inset_left, inset_top, inset_right, inset_bottom; /* display cutout, pixels */
};
void tw_start(const char *bundle_root, const char *macho_path, const TwConfig *config, ANativeWindow *window);
void tw_post_event(int type, int id, float x, float y, ANativeWindow *window, const char *text, int wait_ms);
/* Handles queued events and waits for the next vsync; returns once per frame. */
void tw_run_frame_loop(void (*handle)(int type, int id, float x, float y, ANativeWindow *window, const char *text),
                       void (*frame)(double timestamp));

/* ---- tw_ui.cpp ---- */
void tw_ui_init_bridges(void);
void tw_ui_configure(const TwConfig *config, uint32_t width_px, uint32_t height_px);

/* ---- tw_gl.cpp ---- */
int  tw_gl_init(ANativeWindow *window);
void tw_gl_init_bridges(void);
void tw_gl_set_window(ANativeWindow *window);
int  tw_gl_has_window(void);
void tw_gl_get_size(uint32_t *width, uint32_t *height);

/* ---- tw_audio.cpp ---- */
void tw_audio_init_bridges(void);
void tw_audio_set_active(int active);

/* ---- tw_foundation.cpp ---- */
void tw_foundation_run_delayed(void);
void tw_foundation_flush(void);

/* ---- tw_jni.cpp ---- */
JNIEnv *tw_get_jni_env(void);
void tw_java_show_alert(const char *title, const char *message, const char *const *buttons, int count);
void tw_java_begin_text(const char *text);
void tw_java_end_text(void);
int  tw_java_other_audio_playing(void);
void tw_java_start_failed(void);
int  tw_decode_image_file(const char *path, int *width, int *height, void **rgba_pixels);

}

#endif
