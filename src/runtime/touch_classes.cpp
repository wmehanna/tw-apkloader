/* UITouch and UIEvent. The port creates them, the game reads them. */

#include "../loader/macho_loader.h"

namespace {

struct CGPoint64 {
    double x;
    double y;
};

struct UITouchPayload {
    void     *isa;
    double    x_pt;
    double    y_pt;
    double    prev_x_pt;
    double    prev_y_pt;
    double    timestamp;
    double    force;
    uint64_t  phase;      /* 0=Began, 1=Moved, 2=Stationary, 3=Ended, 4=Cancelled */
    uint64_t  tap_count;
    void     *view;
    void     *window;
    int32_t   pointer_id;
};

struct UIEventPayload {
    void   *isa;
    void   *all_touches_set;
    double  timestamp;
};

static CGPoint64 uitouch_locationInView(void *self, const char *sel, void *view) {
    (void)sel; (void)view;
    if (!self) return {0.0, 0.0};
    auto *t = static_cast<UITouchPayload *>(self);
    return {t->x_pt, t->y_pt};
}

static uint64_t uitouch_phase(void *self, const char *sel) {
    (void)sel;
    return self ? static_cast<UITouchPayload *>(self)->phase : 3ULL;
}

static double uitouch_timestamp(void *self, const char *sel) {
    (void)sel;
    return self ? static_cast<UITouchPayload *>(self)->timestamp : 0.0;
}

static void *uitouch_view(void *self, const char *sel) {
    (void)sel;
    return self ? static_cast<UITouchPayload *>(self)->view : nullptr;
}

static void *uitouch_window(void *self, const char *sel) {
    (void)sel;
    return self ? static_cast<UITouchPayload *>(self)->window : nullptr;
}

static double uievent_timestamp(void *self, const char *sel) {
    (void)sel;
    return self ? static_cast<UIEventPayload *>(self)->timestamp : 0.0;
}

} // namespace

extern "C" {

void oh2_platform_touch_register(void) {
    oh2_objc_ensure_class("UITouch", "NSObject");
    oh2_objc_ensure_class("UIEvent", "NSObject");

    oh2_objc_register_instance_method("UITouch", "locationInView:",          (void *)&uitouch_locationInView);
    oh2_objc_register_instance_method("UITouch", "phase",                    (void *)&uitouch_phase);
    oh2_objc_register_instance_method("UITouch", "timestamp",                (void *)&uitouch_timestamp);
    oh2_objc_register_instance_method("UITouch", "view",                     (void *)&uitouch_view);
    oh2_objc_register_instance_method("UITouch", "window",                   (void *)&uitouch_window);

    oh2_objc_register_instance_method("UIEvent", "timestamp",                (void *)&uievent_timestamp);
}

} // extern "C"
