/*
 * UIKit as Tiny Wings uses it: application and scene lifecycle, screen metrics,
 * display link, touches, alerts and the name text field.
 */
#include "macho_loader.h"
#include "oh2_runtime.h"
#include "tw_platform.h"

#include <android/log.h>
#include <algorithm>
#include <cstring>
#include <ctime>
#include <string>
#include <unordered_map>
#include <vector>

extern "C" {
void oh2_objc_msgSend(void);
void oh2_dispatch_drain_main_queue(void);
}

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "TW_UI", __VA_ARGS__)

namespace {

struct Point { double x, y; };
struct Rect { double x, y, width, height; };
struct Insets { double top, left, bottom, right; };

template <typename R = void *, typename... A>
R msg(void *obj, const char *sel, A... args) {
    return ((R (*)(void *, const char *, A...))oh2_objc_msgSend)(obj, sel, args...);
}
void *retain(void *o) { return oh2_objc_retain_object(o); }
void release(void *o) { oh2_objc_release_object(o); }
void swap_strong(void **slot, void *v) { retain(v); void *old = *slot; *slot = v; release(old); }
void *new_object(const char *cls) { return msg(msg(oh2_objc_get_class(cls), "alloc"), "init"); }
std::string str(void *o) {
    char b[1024];
    const char *s = o ? darwin_cfstring_utf8(o, b, sizeof(b)) : nullptr;
    return s ? s : "";
}
void send_if(void *obj, const char *sel, void *arg) {
    if (oh2_objc_responds(obj, oh2_objc_intern_selector(sel))) msg<void>(obj, sel, arg);
}

/* ---------------------------------------------------------------- screen */

double g_width_px = 2340, g_height_px = 1080, g_scale = 3;
Insets g_insets = {0, 0, 0, 0};
bool g_tablet = false;

Rect screen_bounds() { return {0, 0, g_width_px / g_scale, g_height_px / g_scale}; }
Rect screen_get_bounds(void *, const char *) { return screen_bounds(); }
/* nativeBounds is always reported in portrait. */
Rect screen_native_bounds(void *, const char *) { return {0, 0, g_height_px, g_width_px}; }
double screen_scale(void *, const char *) { return g_scale; }
int64_t device_idiom(void *, const char *) { return g_tablet ? 1 : 0; }
void *device_model(void *, const char *) { return oh2_rt_autorelease_add(oh2_objc_create_string(g_tablet ? "iPad" : "iPhone")); }
void *device_version(void *, const char *) { return oh2_rt_autorelease_add(oh2_objc_create_string("16.0")); }
Insets view_insets(void *, const char *) { return g_insets; }

/* ---------------------------------------------------------------- display link */

struct DisplayLink { void *isa, *target; const char *sel; bool paused; double timestamp; };
std::vector<DisplayLink *> g_links;
void *g_link_target = nullptr;   /* the EAGLView, which drives itself with a display link */

void *link_create(void *cls, const char *, void *target, const char *sel) {
    g_link_target = target;
    DisplayLink *l = (DisplayLink *)oh2_objc_alloc_instance(cls, sizeof(DisplayLink));
    l->target = retain(target);
    l->sel = oh2_objc_intern_selector(sel);
    return oh2_rt_autorelease_add(l);
}
void link_add(void *self, const char *, void *, void *) {
    DisplayLink *l = (DisplayLink *)self;
    if (std::find(g_links.begin(), g_links.end(), l) == g_links.end()) {
        retain(l);
        g_links.push_back(l);
    }
}
void link_invalidate(void *self, const char *) {
    auto it = std::find(g_links.begin(), g_links.end(), (DisplayLink *)self);
    if (it == g_links.end()) return;
    g_links.erase(it);
    swap_strong(&((DisplayLink *)self)->target, nullptr);
    oh2_rt_autorelease_add(self);
}
void link_set_paused(void *self, const char *, uint8_t p) { ((DisplayLink *)self)->paused = p; }
double link_timestamp(void *self, const char *) { return ((DisplayLink *)self)->timestamp; }
double link_duration(void *, const char *) { return 1.0 / 60.0; }
void link_set_rate(void *, const char *, int64_t) {}
void link_set_range(void *, const char *, float, float, float) {}
struct RateRange { float minimum, maximum, preferred; };
RateRange rate_range_make(float lo, float hi, float preferred) { return {lo, hi, preferred}; }

/* ---------------------------------------------------------------- windows and views */

struct Window { void *isa, *root; };
void *g_window = nullptr;

void window_dealloc(void *w) { swap_strong(&((Window *)w)->root, nullptr); }
void *window_init(void *self) {
    oh2_objc_set_dealloc(self, &window_dealloc);
    if (!g_window) g_window = self;   /* later windows only host alerts */
    return self;
}
void *window_init_frame(void *self, const char *, Rect) { return window_init(self); }
void *window_init_scene(void *self, const char *, void *) { return window_init(self); }
void *window_root(void *self, const char *) { return ((Window *)self)->root; }
void window_set_root(void *self, const char *, void *vc) { swap_strong(&((Window *)self)->root, vc); }
void window_show(void *self, const char *) {
    if (self == g_window) msg<void>(((Window *)self)->root, "viewWillLayoutSubviews");
}
void *main_window(void *, const char *) { return g_window; }
void *all_windows(void *, const char *) {
    const void *w = g_window;
    return oh2_rt_autorelease_add(oh2_objc_array_create(&w, w ? 1 : 0));
}

void *g_game_view = nullptr;
bool g_multi_touch = false;
void view_set_multi_touch(void *, const char *, uint8_t on) { g_multi_touch = on; }

void controller_set_view(void *, const char *, void *view) {
    swap_strong(&g_game_view, view);
    if (view) msg<void>(view, "layoutSubviews");
}
void *controller_view(void *, const char *) { return g_game_view; }

void *storyboard_named(void *cls, const char *, void *, void *) {
    return oh2_rt_autorelease_add(oh2_objc_alloc_instance(cls, 64));
}
void *storyboard_initial(void *, const char *) {
    void *vc = new_object("MainViewController");
    msg<void>(vc, "viewDidLoad");
    return oh2_rt_autorelease_add(vc);
}

/* ---------------------------------------------------------------- alerts */

struct AlertAction { void *isa, *title; int64_t style; void *handler; };
struct Alert { void *isa, *title, *message; std::vector<void *> *actions; };
void *g_alert = nullptr;

void action_dealloc(void *o) { release(((AlertAction *)o)->title); release(((AlertAction *)o)->handler); }
void *action_create(void *cls, const char *, void *title, int64_t style, void *handler) {
    AlertAction *a = (AlertAction *)oh2_objc_alloc_instance(cls, sizeof(AlertAction));
    a->title = title ? msg(title, "copy") : nullptr;
    a->style = style;
    a->handler = handler ? msg(handler, "copy") : nullptr;
    oh2_objc_set_dealloc(a, &action_dealloc);
    return oh2_rt_autorelease_add(a);
}
void alert_dealloc(void *o) {
    Alert *a = (Alert *)o;
    release(a->title);
    release(a->message);
    for (void *x : *a->actions) release(x);
    delete a->actions;
}
void *alert_create(void *cls, const char *, void *title, void *message, int64_t) {
    Alert *a = (Alert *)oh2_objc_alloc_instance(cls, sizeof(Alert));
    a->title = title ? msg(title, "copy") : nullptr;
    a->message = message ? msg(message, "copy") : nullptr;
    a->actions = new std::vector<void *>();
    oh2_objc_set_dealloc(a, &alert_dealloc);
    return oh2_rt_autorelease_add(a);
}
void alert_add(void *self, const char *, void *action) { ((Alert *)self)->actions->push_back(retain(action)); }

void show_alert() {
    Alert *a = (Alert *)g_alert;
    std::vector<std::string> titles;
    for (void *x : *a->actions) titles.push_back(str(((AlertAction *)x)->title));
    std::vector<const char *> names;
    for (std::string &t : titles) names.push_back(t.c_str());
    tw_java_show_alert(str(a->title).c_str(), str(a->message).c_str(), names.data(), (int)names.size());
}
void alert_button(int index) {
    Alert *a = (Alert *)g_alert;
    if (!a) return;
    g_alert = nullptr;
    if (index >= 0 && (size_t)index < a->actions->size()) {
        struct Block { void *isa; int32_t flags, reserved; void (*invoke)(void *, void *); };
        void *action = (*a->actions)[(size_t)index];
        Block *b = (Block *)((AlertAction *)action)->handler;
        if (b) b->invoke(b, action);
    }
    release(a);
}
void controller_present(void *, const char *, void *vc, uint8_t, void *completion) {
    if (vc && *(void **)vc == oh2_objc_get_class("UIAlertController")) {
        swap_strong(&g_alert, vc);
        show_alert();
    }
    struct Block { void *isa; int32_t flags, reserved; void (*invoke)(void *); };
    if (completion) ((Block *)completion)->invoke(completion);
}

/* ---------------------------------------------------------------- text field
 * The game draws the name itself; its UITextField is an invisible tap target
 * that brings up the keyboard and reports every change. */

enum { EDITING_BEGIN = 1 << 16, EDITING_CHANGED = 1 << 17, EDITING_END = 1 << 18, EDITING_END_ON_EXIT = 1 << 19 };
struct FieldAction { void *target; const char *sel; uint64_t events; };
struct TextField { void *isa; Rect frame; void *text; bool editing; std::vector<FieldAction> *actions; };
TextField *g_field = nullptr;   /* the one currently in the view */
bool g_field_pressed = false;

void field_dealloc(void *o) {
    if (o == g_field) g_field = nullptr;
    release(((TextField *)o)->text);
    delete ((TextField *)o)->actions;
}
void *field_init(void *self, const char *, Rect frame) {
    TextField *f = (TextField *)self;
    f->frame = frame;
    f->text = oh2_objc_create_string("");
    f->actions = new std::vector<FieldAction>();
    oh2_objc_set_dealloc(f, &field_dealloc);
    return self;
}
void *field_text(void *self, const char *) { return ((TextField *)self)->text; }
void field_set_text(void *self, const char *, void *text) {
    TextField *f = (TextField *)self;
    void *copy = text ? msg(text, "copy") : oh2_objc_create_string("");
    bool changed = str(copy) != str(f->text);
    oh2_rt_autorelease_add(f->text);
    f->text = copy;
    if (changed && f->editing) tw_java_begin_text(str(copy).c_str());
}
void field_set_center(void *self, const char *, Point p) {
    Rect &r = ((TextField *)self)->frame;
    r.x = p.x - r.width / 2;
    r.y = p.y - r.height / 2;
}
void field_add_action(void *self, const char *, void *target, const char *sel, uint64_t events) {
    ((TextField *)self)->actions->push_back({target, oh2_objc_intern_selector(sel), events});
}
void field_send(TextField *f, uint64_t event) {
    retain(f);
    std::vector<FieldAction> actions = *f->actions;
    for (FieldAction &a : actions) if (a.events & event) msg<void>(a.target, a.sel, (void *)f);
    release(f);
}
uint8_t field_focus(void *self, const char *) {
    TextField *f = (TextField *)self;
    if (f->editing) return 1;
    f->editing = true;
    field_send(f, EDITING_BEGIN);
    tw_java_begin_text(str(f->text).c_str());
    return 1;
}
uint8_t field_unfocus(void *self, const char *) {
    TextField *f = (TextField *)self;
    if (!f->editing) return 1;
    f->editing = false;
    tw_java_end_text();
    field_send(f, EDITING_END);
    return 1;
}
void view_add_subview(void *, const char *, void *view) {
    if (!view || *(void **)view != oh2_objc_get_class("UITextField")) return;
    retain(view);
    if (g_field) release(g_field);
    g_field = (TextField *)view;
}
void view_remove(void *self, const char *sel) {
    if (self != g_field) return;
    field_unfocus(self, sel);
    g_field = nullptr;
    release(self);
}

/* ---------------------------------------------------------------- touches */

struct Touch {   /* layout shared with touch_bridge.cpp */
    void *isa;
    double x, y, prev_x, prev_y, timestamp, force;
    uint64_t phase, tap_count;
    void *view, *window;
    int32_t pointer_id;
};
struct TouchEvent { void *isa, *touches; double timestamp; };
std::unordered_map<int, Touch *> g_touches;

double now() {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}
void deliver(Touch *t, const char *sel) {
    void *item = t;
    void *set = oh2_rt_autorelease_add(oh2_objc_set_create(&item, 1));
    TouchEvent *ev = (TouchEvent *)oh2_objc_alloc_instance(oh2_objc_get_class("UIEvent"), sizeof(TouchEvent));
    ev->touches = set;
    ev->timestamp = t->timestamp;
    oh2_rt_autorelease_add(ev);
    msg<void>(g_game_view, sel, set, (void *)ev);
}
bool in_field(double x, double y) {
    if (!g_field) return false;
    const Rect &r = g_field->frame;
    return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}
void end_touch(int id, const char *sel, uint64_t phase) {
    auto it = g_touches.find(id);
    if (it == g_touches.end()) return;
    Touch *t = it->second;
    g_touches.erase(it);
    t->phase = phase;
    t->timestamp = now();
    deliver(t, sel);
    release(t);
}
void cancel_touches() {
    g_field_pressed = false;
    while (!g_touches.empty()) end_touch(g_touches.begin()->first, "touchesCancelled:withEvent:", 4);
}
/* x and y are fractions of the view, so window scaling does not matter. */
void touch(int type, int id, float fx, float fy) {
    if (!g_game_view) return;
    Rect b = screen_bounds();
    double x = fx * b.width, y = fy * b.height;
    if (type == TW_EVENT_TOUCH_CANCEL) return cancel_touches();
    if (type == TW_EVENT_TOUCH_DOWN) {
        if (g_touches.empty() && in_field(x, y)) { g_field_pressed = true; return; }
        if (!g_touches.empty() && !g_multi_touch) return;
        Touch *t = (Touch *)oh2_objc_alloc_instance(oh2_objc_get_class("UITouch"), sizeof(Touch));
        t->x = t->prev_x = x;
        t->y = t->prev_y = y;
        t->timestamp = now();
        t->force = 1;
        t->tap_count = 1;
        t->view = g_game_view;
        t->window = g_window;
        t->pointer_id = id;
        if (g_touches.count(id)) end_touch(id, "touchesCancelled:withEvent:", 4);
        g_touches[id] = t;
        return deliver(t, "touchesBegan:withEvent:");
    }
    if (g_field_pressed) {
        if (type != TW_EVENT_TOUCH_UP) return;
        g_field_pressed = false;
        if (in_field(x, y)) field_focus(g_field, nullptr);
        return;
    }
    auto it = g_touches.find(id);
    if (it == g_touches.end()) return;
    Touch *t = it->second;
    t->prev_x = t->x;
    t->prev_y = t->y;
    t->x = x;
    t->y = y;
    if (type == TW_EVENT_TOUCH_UP) return end_touch(id, "touchesEnded:withEvent:", 3);
    t->phase = 1;
    t->timestamp = now();
    deliver(t, "touchesMoved:withEvent:");
}

/* ---------------------------------------------------------------- lifecycle */

void *g_scene = nullptr, *g_scene_delegate = nullptr;
void *app_scenes(void *, const char *) { return oh2_rt_autorelease_add(oh2_objc_set_create(&g_scene, g_scene ? 1 : 0)); }
void *scene_delegate(void *, const char *) { return g_scene_delegate; }
bool g_active = false, g_background = false;

void set_active(bool active) {
    if (active == g_active) return;
    g_active = active;
    if (active) {
        tw_audio_set_active(1);
        send_if(g_scene_delegate, "sceneDidBecomeActive:", g_scene);
    } else {
        cancel_touches();
        if (g_field) field_unfocus(g_field, nullptr);
        send_if(g_scene_delegate, "sceneWillResignActive:", g_scene);
        tw_audio_set_active(0);
        tw_foundation_flush();
    }
}
void set_background(bool background) {
    if (background == g_background) return;
    g_background = background;
    if (background) set_active(false);
    send_if(g_scene_delegate, background ? "sceneDidEnterBackground:" : "sceneWillEnterForeground:", g_scene);
    if (background) tw_foundation_flush();
}

void handle_event(int type, int id, float x, float y, ANativeWindow *window, const char *text) {
    switch (type) {
        case TW_EVENT_TOUCH_DOWN: case TW_EVENT_TOUCH_MOVE: case TW_EVENT_TOUCH_UP: case TW_EVENT_TOUCH_CANCEL:
            return touch(type, id, x, y);
        case TW_EVENT_SURFACE:
            tw_gl_set_window(window);
            /* A paused game draws nothing by itself, which would leave the new surface black. */
            if (window && g_links.empty() && g_link_target) msg(g_link_target, "renderScene");
            return;
        case TW_EVENT_RESUME: return set_active(true);
        case TW_EVENT_PAUSE: return set_active(false);
        case TW_EVENT_FOREGROUND: return set_background(false);
        case TW_EVENT_BACKGROUND: return set_background(true);
        case TW_EVENT_ALERT_BUTTON:
            if (id == -1 && g_alert) return show_alert();   /* its window was lost: ask again */
            return alert_button(id);
        case TW_EVENT_TEXT_CHANGED:
            if (!g_field || !g_field->editing) return;
            oh2_rt_autorelease_add(g_field->text);
            g_field->text = oh2_objc_create_string(text);
            return field_send(g_field, EDITING_CHANGED);
        case TW_EVENT_TEXT_DONE:
            if (!g_field || !g_field->editing) return;
            field_send(g_field, EDITING_END_ON_EXIT);
            if (g_field) field_unfocus(g_field, nullptr);
            return;
    }
}

void frame(double timestamp) {
    oh2_dispatch_drain_main_queue();
    oh2_runtime_drain_timers();
    tw_foundation_run_delayed();
    if (!tw_gl_has_window()) return;
    std::vector<DisplayLink *> links = g_links;
    for (DisplayLink *l : links) {
        if (l->paused || !l->target) continue;
        l->timestamp = timestamp;
        msg<void>(l->target, l->sel, (void *)l);
    }
}

int application_main(int, char **, void *, void *delegate_name) {
    oh2_set_ios_main_thread();
    void *pool = oh2_rt_autorelease_push();
    void *app = msg(oh2_objc_get_class("UIApplication"), "sharedApplication");
    std::string name = str(delegate_name);
    void *app_delegate = new_object(oh2_objc_get_class(name.c_str()) ? name.c_str() : "glideGameAppDelegate");
    msg<void>(app, "setDelegate:", app_delegate);
    send_if(app_delegate, "applicationDidFinishLaunching:", app);

    g_scene = oh2_objc_alloc_instance(oh2_objc_get_class("UIWindowScene"), 64);
    g_scene_delegate = new_object("SceneDelegate");
    void *options = oh2_objc_alloc_instance(oh2_objc_get_class("UISceneConnectionOptions"), 64);
    msg<void>(g_scene_delegate, "scene:willConnectToSession:options:", g_scene, (void *)nullptr, options);
    set_active(true);
    oh2_rt_autorelease_pop(pool);
    LOGI("game started");

    tw_run_frame_loop(&handle_event, &frame);
    return 0;
}

void *empty_set(void *, const char *) { return oh2_rt_autorelease_add(oh2_objc_set_create(nullptr, 0)); }

} // namespace

extern "C" void tw_ui_configure(const TwConfig *c, uint32_t w, uint32_t h) {
    g_width_px = w;
    g_height_px = h;
    /* The iPad layout is made for 4:3. Wider tablets fit the phone layout better. */
    g_tablet = c->tablet && (double)w / h < 1.5;
    /* Phone layouts exist for 2x and 3x screens; 3x needs 1078 pixels of height. */
    g_scale = !g_tablet && h >= 1078 ? 3.0 : 2.0;
    g_insets = {c->inset_top / g_scale, c->inset_left / g_scale, c->inset_bottom / g_scale, c->inset_right / g_scale};
    oh2_ui_set_screen_dimensions(w, h, g_scale);
    oh2_ui_set_physical_dimensions(w, h);
    LOGI("%ux%u at %.0fx, %s layout, insets l=%.0f r=%.0f", w, h, g_scale, g_tablet ? "tablet" : "phone", g_insets.left, g_insets.right);
}

extern "C" void tw_ui_init_bridges(void) {
    auto cls = [](const char *c, const char *s, auto f) { oh2_objc_register_class_method(c, s, (void *)f); };
    auto ins = [](const char *c, const char *s, auto f) { oh2_objc_register_instance_method(c, s, (void *)f); };
    oh2_objc_ensure_class("UISceneConnectionOptions", "NSObject");

    ins("UIScreen", "bounds", screen_get_bounds);
    ins("UIScreen", "nativeBounds", screen_native_bounds);
    ins("UIScreen", "scale", screen_scale);
    ins("UIScreen", "nativeScale", screen_scale);
    ins("UIDevice", "userInterfaceIdiom", device_idiom);
    ins("UITraitCollection", "userInterfaceIdiom", device_idiom);
    ins("UIDevice", "model", device_model);
    ins("UIDevice", "systemVersion", device_version);

    cls("CADisplayLink", "displayLinkWithTarget:selector:", link_create);
    ins("CADisplayLink", "addToRunLoop:forMode:", link_add);
    ins("CADisplayLink", "invalidate", link_invalidate);
    ins("CADisplayLink", "setPaused:", link_set_paused);
    ins("CADisplayLink", "timestamp", link_timestamp);
    ins("CADisplayLink", "duration", link_duration);
    ins("CADisplayLink", "setPreferredFramesPerSecond:", link_set_rate);
    ins("CADisplayLink", "setFrameInterval:", link_set_rate);
    ins("CADisplayLink", "setPreferredFrameRateRange:", link_set_range);
    oh2_symbol_register_override("_CAFrameRateRangeMake", (void *)&rate_range_make);

    ins("UIWindow", "initWithFrame:", window_init_frame);
    ins("UIWindow", "initWithWindowScene:", window_init_scene);
    ins("UIWindow", "rootViewController", window_root);
    ins("UIWindow", "setRootViewController:", window_set_root);
    ins("UIWindow", "makeKeyAndVisible", window_show);
    ins("UIWindow", "safeAreaInsets", view_insets);
    ins("UIWindow", "bounds", screen_get_bounds);
    ins("UIWindow", "frame", screen_get_bounds);
    ins("UIApplication", "keyWindow", main_window);
    ins("UIApplication", "windows", all_windows);
    ins("UIApplication", "connectedScenes", app_scenes);
    ins("UIWindowScene", "delegate", scene_delegate);
    ins("UIView", "window", main_window);
    ins("UIView", "safeAreaInsets", view_insets);
    ins("UIView", "setMultipleTouchEnabled:", view_set_multi_touch);
    ins("UIView", "addSubview:", view_add_subview);
    ins("UIView", "removeFromSuperview", view_remove);
    ins("UIViewController", "view", controller_view);
    ins("UIViewController", "setView:", controller_set_view);
    ins("UIViewController", "presentViewController:animated:completion:", controller_present);
    cls("UIStoryboard", "storyboardWithName:bundle:", storyboard_named);
    ins("UIStoryboard", "instantiateInitialViewController", storyboard_initial);
    ins("UISceneConnectionOptions", "userActivities", empty_set);

    cls("UIAlertController", "alertControllerWithTitle:message:preferredStyle:", alert_create);
    ins("UIAlertController", "addAction:", alert_add);
    cls("UIAlertAction", "actionWithTitle:style:handler:", action_create);

    ins("UITextField", "initWithFrame:", field_init);
    ins("UITextField", "text", field_text);
    ins("UITextField", "setText:", field_set_text);
    ins("UITextField", "setCenter:", field_set_center);
    ins("UITextField", "addTarget:action:forControlEvents:", field_add_action);
    ins("UITextField", "becomeFirstResponder", field_focus);
    ins("UITextField", "resignFirstResponder", field_unfocus);
    ins("UITextField", "removeFromSuperview", view_remove);

    oh2_symbol_register_override("_UIApplicationMain", (void *)&application_main);
}
