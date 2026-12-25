/*
 * ui_bridges.cpp - UIKit and QuartzCore.
 */

#include "oh2_runtime.h"
#include "../loader/macho_loader.h"

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <unordered_map>

extern "C" {
void oh2_objc_msgSend(void);
}

struct CGRect64 {
    double x;
    double y;
    double width;
    double height;
};

namespace {

static std::mutex g_ui_mutex;
static void *g_ui_application = nullptr;
static void *g_ui_app_delegate = nullptr;
static void *g_ui_window      = nullptr;
static void *g_ui_screen      = nullptr;
static void *g_ui_device      = nullptr;
static std::atomic<uint32_t> g_screen_w_px{2340};
static std::atomic<uint32_t> g_screen_h_px{1080};
static double                g_screen_scale = 2.0;

struct UIObjAssoc {
    CGRect64          frame{0.0, 0.0, 0.0, 0.0};
    void             *layer{nullptr};
};

static std::unordered_map<void *, UIObjAssoc> g_ui_assoc;

static void *ensure_view_layer(void *self) {
    if (!self) return nullptr;
    {
        std::lock_guard<std::mutex> lk(g_ui_mutex);
        auto it = g_ui_assoc.find(self);
        if (it != g_ui_assoc.end() && it->second.layer) {
            return it->second.layer;
        }
    }
    void *self_cls = *(void **)self;
    void *layer_cls = nullptr;
    if (self_cls) {
        typedef void *(*layer_cls_fn_t)(void *, const char *);
        layer_cls = ((layer_cls_fn_t)oh2_objc_msgSend)(self_cls, "layerClass");
    }
    if (!layer_cls) {
        layer_cls = oh2_objc_get_class("CALayer");
    }
    typedef void *(*obj0_fn_t)(void *, const char *);
    void *layer = ((obj0_fn_t)oh2_objc_msgSend)(layer_cls, "alloc");
    layer = ((obj0_fn_t)oh2_objc_msgSend)(layer, "init");
    if (!layer) {
        layer = oh2_objc_alloc_instance(oh2_objc_get_class("CALayer"), 128);
    }
    if (layer) oh2_objc_mark_immortal(layer);
    std::lock_guard<std::mutex> lk(g_ui_mutex);
    UIObjAssoc &a = g_ui_assoc[self];
    if (!a.layer) a.layer = layer;
    return a.layer;
}

/* UIApplication */
static void *uiapp_sharedApplication(void *cls, const char *sel) {
    (void)cls; (void)sel;
    std::lock_guard<std::mutex> lk(g_ui_mutex);
    if (!g_ui_application) {
        g_ui_application = oh2_objc_alloc_instance(oh2_objc_get_class("UIApplication"), 64);
        oh2_objc_mark_immortal(g_ui_application);
    }
    return g_ui_application;
}

static void *uiapp_delegate(void *self, const char *sel) {
    (void)self; (void)sel;
    std::lock_guard<std::mutex> lk(g_ui_mutex);
    return g_ui_app_delegate;
}

static void uiapp_setDelegate(void *self, const char *sel, void *del) {
    (void)self; (void)sel;
    std::lock_guard<std::mutex> lk(g_ui_mutex);
    g_ui_app_delegate = del;
}

static uint8_t uiapp_openURL(void *self, const char *sel, void *url) {
    (void)self; (void)sel; (void)url;
    return 0;
}

static int64_t uiapp_statusBarOrientation(void *self, const char *sel) {
    (void)self; (void)sel;
    return 3; /* UIInterfaceOrientationLandscapeRight */
}

static void uiapp_noop_1(void *self, const char *sel, uint64_t arg) {
    (void)self; (void)sel; (void)arg;
}

/* UIWindow & UIView */
static void *uiview_initWithFrame(void *self, const char *sel, CGRect64 frame) {
    (void)sel;
    if (!self) return nullptr;
    {
        std::lock_guard<std::mutex> lk(g_ui_mutex);
        g_ui_assoc[self].frame = frame;
        if (*(void **)self == oh2_objc_get_class("UIWindow")) {
            g_ui_window = self;
        }
    }
    ensure_view_layer(self);
    return self;
}

static CGRect64 uiview_bounds(void *self, const char *sel) {
    (void)sel;
    if (self) {
        std::lock_guard<std::mutex> lk(g_ui_mutex);
        auto it = g_ui_assoc.find(self);
        if (it != g_ui_assoc.end() && it->second.frame.width > 0.0 && it->second.frame.height > 0.0) {
            return it->second.frame;
        }
    }
    double sc = (g_screen_scale > 0.0) ? g_screen_scale : 2.0;
    return {0.0, 0.0, (double)g_screen_w_px.load() / sc, (double)g_screen_h_px.load() / sc};
}

static void uiview_setFrame(void *self, const char *sel, CGRect64 frame) {
    (void)sel;
    if (self) {
        std::lock_guard<std::mutex> lk(g_ui_mutex);
        g_ui_assoc[self].frame = frame;
    }
}

static void uiview_noop_u64(void *self, const char *sel, uint64_t v) {
    (void)self; (void)sel; (void)v;
}

static double uiview_contentScaleFactor(void *self, const char *sel) {
    (void)self; (void)sel;
    return g_screen_scale > 0.0 ? g_screen_scale : 2.0;
}

static void uiview_setContentScaleFactor(void *self, const char *sel, double scale) {
    (void)self; (void)sel; (void)scale;
}

static void *uiview_layerClass(void *cls, const char *sel) {
    (void)cls; (void)sel;
    return oh2_objc_get_class("CALayer");
}

static void *uiscreen_mainScreen(void *cls, const char *sel);

static void *uiwindowscene_session(void *self, const char *sel) {
    (void)self; (void)sel;
    return nullptr;
}

static void uivc_viewDidLoad(void *self, const char *sel) {
    (void)self; (void)sel;
}

/* UIScreen */
static void *uiscreen_mainScreen(void *cls, const char *sel) {
    (void)cls; (void)sel;
    std::lock_guard<std::mutex> lk(g_ui_mutex);
    if (!g_ui_screen) {
        g_ui_screen = oh2_objc_alloc_instance(oh2_objc_get_class("UIScreen"), 64);
        oh2_objc_mark_immortal(g_ui_screen);
    }
    double sc = (g_screen_scale > 0.0) ? g_screen_scale : 2.0;
    g_ui_assoc[g_ui_screen].frame = {
        0.0, 0.0, (double)g_screen_w_px.load() / sc, (double)g_screen_h_px.load() / sc
    };
    return g_ui_screen;
}

/* UIDevice */
static void *uidevice_currentDevice(void *cls, const char *sel) {
    (void)cls; (void)sel;
    std::lock_guard<std::mutex> lk(g_ui_mutex);
    if (!g_ui_device) {
        g_ui_device = oh2_objc_alloc_instance(oh2_objc_get_class("UIDevice"), 64);
        oh2_objc_mark_immortal(g_ui_device);
    }
    return g_ui_device;
}

static void uidevice_noop(void *self, const char *sel) {
    (void)self; (void)sel;
}

/* UIView, UIResponder and UIViewController */
static uint8_t ui_yes(void *s, const char *sel) { (void)s; (void)sel; return 1; }
static void ui_noop1(void *s, const char *sel, void *a) { (void)s; (void)sel; (void)a; }
static void ui_dismissVC(void *s, const char *sel, uint8_t anim, void *blk) {
    (void)s; (void)sel; (void)anim;
    if (blk) {
        struct Blk0 { void *isa; int32_t f, r; void (*inv)(void *); };
        auto *b = (Blk0 *)blk;
        if (b->inv) b->inv(blk);
    }
}
} // namespace

extern "C" {

void oh2_ui_set_screen_dimensions(uint32_t width_px, uint32_t height_px, double scale) {
    if (width_px > 0) g_screen_w_px.store(width_px);
    if (height_px > 0) g_screen_h_px.store(height_px);
    if (scale > 0.0) g_screen_scale = scale;
}

void oh2_register_ui_bridges(void) {
    /* UIApplication */
    oh2_objc_register_class_method("UIApplication",    "sharedApplication",           (void *)&uiapp_sharedApplication);
    oh2_objc_register_instance_method("UIApplication", "delegate",                    (void *)&uiapp_delegate);
    oh2_objc_register_instance_method("UIApplication", "setDelegate:",                (void *)&uiapp_setDelegate);
    oh2_objc_register_instance_method("UIApplication", "openURL:",                    (void *)&uiapp_openURL);
    oh2_objc_register_instance_method("UIApplication", "statusBarOrientation",        (void *)&uiapp_statusBarOrientation);
    oh2_objc_register_instance_method("UIApplication", "setIdleTimerDisabled:",       (void *)&uiapp_noop_1);

    /* UIWindow */
    oh2_objc_register_instance_method("UIWindowScene", "session",            (void *)&uiwindowscene_session);

    /* UIView */
    oh2_objc_register_class_method("UIView",       "layerClass",      (void *)&uiview_layerClass);
    oh2_objc_register_instance_method("UIView",    "initWithFrame:",  (void *)&uiview_initWithFrame);
    oh2_objc_register_instance_method("UIView",    "bounds",          (void *)&uiview_bounds);
    oh2_objc_register_instance_method("UIView",    "frame",           (void *)&uiview_bounds);
    oh2_objc_register_instance_method("UIView",    "setFrame:",       (void *)&uiview_setFrame);
    oh2_objc_register_instance_method("UIView",    "setBackgroundColor:",          (void *)&uiview_noop_u64);
    oh2_objc_register_instance_method("UIView",    "contentScaleFactor",       (void *)&uiview_contentScaleFactor);
    oh2_objc_register_instance_method("UIView",    "setContentScaleFactor:",   (void *)&uiview_setContentScaleFactor);
    oh2_objc_register_instance_method("UIView",    "becomeFirstResponder",     (void *)&ui_yes);
    oh2_objc_register_instance_method("UIView",    "resignFirstResponder",     (void *)&ui_yes);
    oh2_objc_register_instance_method("UIView",    "setWindow:",               (void *)&ui_noop1);
    oh2_objc_register_instance_method("UIResponder", "becomeFirstResponder",   (void *)&ui_yes);
    oh2_objc_register_instance_method("UIResponder", "resignFirstResponder",   (void *)&ui_yes);

    /* UIViewController */
    oh2_objc_register_instance_method("UIViewController", "viewDidLoad",                             (void *)&uivc_viewDidLoad);
    oh2_objc_register_instance_method("UIViewController", "dismissViewControllerAnimated:completion:", (void *)&ui_dismissVC);

    /* UIScreen */
    oh2_objc_register_class_method("UIScreen",    "mainScreen",   (void *)&uiscreen_mainScreen);

    /* UIDevice */
    oh2_objc_register_class_method("UIDevice",    "currentDevice",                          (void *)&uidevice_currentDevice);
    oh2_objc_register_instance_method("UIDevice", "beginGeneratingDeviceOrientationNotifications", (void *)&uidevice_noop);
}
} /* extern "C" */
