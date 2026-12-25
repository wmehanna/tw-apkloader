/*
 * ui_bridges.cpp - UIKit and QuartzCore.
 */

#include "oh2_runtime.h"
#include "../loader/macho_loader.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <unordered_map>
#include <vector>

extern "C" {
void oh2_objc_msgSend(void);
void oh2_dispatch_drain_main_queue(void);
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
static std::atomic<uint32_t> g_phys_w_px{2340};
static std::atomic<uint32_t> g_phys_h_px{1080};
static double                g_screen_scale = 2.0;

struct UIObjAssoc {
    CGRect64          frame{0.0, 0.0, 0.0, 0.0};
    void             *root_vc{nullptr};
    void             *vc_view{nullptr};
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
        layer_cls = oh2_objc_get_class("CAMetalLayer");
    }
    typedef void *(*obj0_fn_t)(void *, const char *);
    void *layer = ((obj0_fn_t)oh2_objc_msgSend)(layer_cls, "alloc");
    layer = ((obj0_fn_t)oh2_objc_msgSend)(layer, "init");
    if (!layer) {
        layer = oh2_objc_alloc_instance(oh2_objc_get_class("CAMetalLayer"), 128);
    }
    if (layer) oh2_objc_mark_immortal(layer);
    std::lock_guard<std::mutex> lk(g_ui_mutex);
    UIObjAssoc &a = g_ui_assoc[self];
    if (!a.layer) a.layer = layer;
    return a.layer;
}

/* UIApplication */
static void *m2_uiapp_sharedApplication(void *cls, const char *sel) {
    (void)cls; (void)sel;
    std::lock_guard<std::mutex> lk(g_ui_mutex);
    if (!g_ui_application) {
        g_ui_application = oh2_objc_alloc_instance(oh2_objc_get_class("UIApplication"), 64);
        oh2_objc_mark_immortal(g_ui_application);
    }
    return g_ui_application;
}

static void *m2_uiapp_delegate(void *self, const char *sel) {
    (void)self; (void)sel;
    std::lock_guard<std::mutex> lk(g_ui_mutex);
    return g_ui_app_delegate;
}

static void m2_uiapp_setDelegate(void *self, const char *sel, void *del) {
    (void)self; (void)sel;
    std::lock_guard<std::mutex> lk(g_ui_mutex);
    g_ui_app_delegate = del;
}

static uint8_t m2_uiapp_openURL(void *self, const char *sel, void *url) {
    (void)self; (void)sel; (void)url;
    return 0;
}

static int64_t m2_uiapp_statusBarOrientation(void *self, const char *sel) {
    (void)self; (void)sel;
    return 3; /* UIInterfaceOrientationLandscapeRight */
}

static void m2_uiapp_noop_1(void *self, const char *sel, uint64_t arg) {
    (void)self; (void)sel; (void)arg;
}

/* UIWindow & UIView */
static void *m2_uiview_initWithFrame(void *self, const char *sel, CGRect64 frame) {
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

static CGRect64 m2_uiview_bounds(void *self, const char *sel) {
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

static void m2_uiview_setFrame(void *self, const char *sel, CGRect64 frame) {
    (void)sel;
    if (self) {
        std::lock_guard<std::mutex> lk(g_ui_mutex);
        g_ui_assoc[self].frame = frame;
    }
}

static void m2_uiview_noop_u64(void *self, const char *sel, uint64_t v) {
    (void)self; (void)sel; (void)v;
}

static double m2_uiview_contentScaleFactor(void *self, const char *sel) {
    (void)self; (void)sel;
    return g_screen_scale > 0.0 ? g_screen_scale : 2.0;
}

static void m2_uiview_setContentScaleFactor(void *self, const char *sel, double scale) {
    (void)self; (void)sel; (void)scale;
}

static void *m2_uiview_layerClass(void *cls, const char *sel) {
    (void)cls; (void)sel;
    return oh2_objc_get_class("CAMetalLayer");
}

static void *m2_uiscreen_mainScreen(void *cls, const char *sel);

static void *m2_uiwindowscene_session(void *self, const char *sel) {
    (void)self; (void)sel;
    return nullptr;
}

static void m2_uivc_viewDidLoad(void *self, const char *sel) {
    (void)self; (void)sel;
}

struct MinimalBlockHead {
    void *isa;
    int32_t flags;
    int32_t reserved;
    void (*invoke)(void *);
};

static void *m2_uiimageview_initWithImage(void *self, const char *sel, void *img) {
    (void)sel; (void)img;
    return self;
}

/* UIScreen */
static void *m2_uiscreen_mainScreen(void *cls, const char *sel) {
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
static void *m2_uidevice_currentDevice(void *cls, const char *sel) {
    (void)cls; (void)sel;
    std::lock_guard<std::mutex> lk(g_ui_mutex);
    if (!g_ui_device) {
        g_ui_device = oh2_objc_alloc_instance(oh2_objc_get_class("UIDevice"), 64);
        oh2_objc_mark_immortal(g_ui_device);
    }
    return g_ui_device;
}

static void m2_uidevice_noop(void *self, const char *sel) {
    (void)self; (void)sel;
}

/* UIView / UIResponder / UIFont / UIPasteboard / Haptics M5 helpers */
struct UIEdgeInsets64 { double top, left, bottom, right; };
static uint8_t m2_ui_yes(void *s, const char *sel) { (void)s; (void)sel; return 1; }
static void m2_ui_noop0(void *s, const char *sel) { (void)s; (void)sel; }
static void m2_ui_noop1(void *s, const char *sel, void *a) { (void)s; (void)sel; (void)a; }
static void m2_ui_dismissVC(void *s, const char *sel, uint8_t anim, void *blk) {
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

void oh2_ui_set_physical_dimensions(uint32_t width_px, uint32_t height_px) {
    if (width_px > 0) g_phys_w_px.store(width_px);
    if (height_px > 0) g_phys_h_px.store(height_px);
}

void oh2_m2_register_ui_bridges(void) {
    /* UIApplication */
    oh2_objc_register_class_method("UIApplication",    "sharedApplication",           (void *)&m2_uiapp_sharedApplication);
    oh2_objc_register_instance_method("UIApplication", "delegate",                    (void *)&m2_uiapp_delegate);
    oh2_objc_register_instance_method("UIApplication", "setDelegate:",                (void *)&m2_uiapp_setDelegate);
    oh2_objc_register_instance_method("UIApplication", "openURL:",                    (void *)&m2_uiapp_openURL);
    oh2_objc_register_instance_method("UIApplication", "statusBarOrientation",        (void *)&m2_uiapp_statusBarOrientation);
    oh2_objc_register_instance_method("UIApplication", "setIdleTimerDisabled:",       (void *)&m2_uiapp_noop_1);

    /* UIWindow */
    oh2_objc_register_instance_method("UIWindowScene", "session",            (void *)&m2_uiwindowscene_session);

    /* UIView */
    oh2_objc_register_class_method("UIView",       "layerClass",      (void *)&m2_uiview_layerClass);
    oh2_objc_register_instance_method("UIView",    "initWithFrame:",  (void *)&m2_uiview_initWithFrame);
    oh2_objc_register_instance_method("UIView",    "bounds",          (void *)&m2_uiview_bounds);
    oh2_objc_register_instance_method("UIView",    "frame",           (void *)&m2_uiview_bounds);
    oh2_objc_register_instance_method("UIView",    "setFrame:",       (void *)&m2_uiview_setFrame);
    oh2_objc_register_instance_method("UIView",    "setBackgroundColor:",          (void *)&m2_uiview_noop_u64);
    oh2_objc_register_instance_method("UIView",    "contentScaleFactor",       (void *)&m2_uiview_contentScaleFactor);
    oh2_objc_register_instance_method("UIView",    "setContentScaleFactor:",   (void *)&m2_uiview_setContentScaleFactor);
    oh2_objc_register_instance_method("UIView",    "becomeFirstResponder",     (void *)&m2_ui_yes);
    oh2_objc_register_instance_method("UIView",    "resignFirstResponder",     (void *)&m2_ui_yes);
    oh2_objc_register_instance_method("UIView",    "setWindow:",               (void *)&m2_ui_noop1);
    oh2_objc_register_instance_method("UIResponder", "becomeFirstResponder",   (void *)&m2_ui_yes);
    oh2_objc_register_instance_method("UIResponder", "resignFirstResponder",   (void *)&m2_ui_yes);

    /* UIViewController */
    oh2_objc_register_instance_method("UIViewController", "viewDidLoad",                             (void *)&m2_uivc_viewDidLoad);
    oh2_objc_register_instance_method("UIViewController", "dismissViewControllerAnimated:completion:", (void *)&m2_ui_dismissVC);

    /* UIImage / UIImageView */
    oh2_objc_register_instance_method("UIImageView", "initWithImage:",                        (void *)&m2_uiimageview_initWithImage);

    /* UIScreen */
    oh2_objc_register_class_method("UIScreen",    "mainScreen",   (void *)&m2_uiscreen_mainScreen);

    /* UIFont, UIPasteboard, Haptic Feedback */
    oh2_objc_register_instance_method("UIImpactFeedbackGenerator", "prepare",        (void *)&m2_ui_noop0);
    oh2_objc_register_instance_method("UINotificationFeedbackGenerator", "prepare",              (void *)&m2_ui_noop0);
    oh2_objc_register_instance_method("UISelectionFeedbackGenerator", "prepare",                 (void *)&m2_ui_noop0);

    oh2_objc_ensure_class("UITraitCollection", "NSObject");

    /* UIDevice */
    oh2_objc_register_class_method("UIDevice",    "currentDevice",                          (void *)&m2_uidevice_currentDevice);
    oh2_objc_register_instance_method("UIDevice", "beginGeneratingDeviceOrientationNotifications", (void *)&m2_uidevice_noop);

}
} /* extern "C" */
