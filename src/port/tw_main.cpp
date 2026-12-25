/*
 * Game thread. Everything the game does (UIKit callbacks, display link, timers,
 * OpenGL) runs here; the Android UI thread only posts events.
 */
#include "macho_loader.h"
#include "oh2_runtime.h"
#include "tw_platform.h"

#include <android/choreographer.h>
#include <android/log.h>
#include <android/looper.h>
#include <android/native_window.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <dirent.h>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "TW_NATIVE", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "TW_NATIVE", __VA_ARGS__)

extern "C" void tw_bridges_init(void);
extern "C" void tw_selftest(void);
extern "C" void oh2_platform_touch_register(void);

namespace {

struct Event {
    int type = 0, id = 0;
    float x = 0, y = 0;
    ANativeWindow *window = nullptr;
    std::string text;
    std::shared_ptr<bool> done;
};

std::mutex g_mutex;
std::condition_variable g_done_cv;
std::deque<Event> g_events;
ALooper *g_looper = nullptr;
bool g_started = false;
bool g_failed = false;       /* the game never started or has ended */

double g_vsync = 0;          /* 0 until the next vsync arrives */
bool g_vsync_requested = false;

void on_vsync(int64_t nanos, void *) {
    g_vsync_requested = false;
    g_vsync = (double)nanos * 1e-9;
}

struct StartArgs { std::string root, macho; TwConfig config; ANativeWindow *window; };

/* Early versions of this port could leave an empty save behind. The game then finds
   the file, cannot read it and never writes that save again. */
void remove_empty_saves(const std::string &dir) {
    DIR *d = opendir(dir.c_str());
    if (!d) return;
    while (dirent *e = readdir(d)) {
        std::string path = dir + "/" + e->d_name;
        struct stat st;
        if (stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 0) {
            LOGI("removing empty save %s", e->d_name);
            unlink(path.c_str());
        }
    }
    closedir(d);
}

void run_game(const StartArgs &a) {
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_looper = ALooper_prepare(0);
    }
    remove_empty_saves(a.root + "/Documents");
    oh2_objc_set_bundle_root(a.root.c_str());
    oh2_runtime_init(a.root.c_str());
    tw_bridges_init();
    tw_gl_init_bridges();
    oh2_platform_touch_register();
    tw_ui_init_bridges();
    tw_audio_init_bridges();

    if (tw_gl_init(a.window) != 0) { LOGE("graphics start-up failed"); return; }
    uint32_t w = 0, h = 0;
    tw_gl_get_size(&w, &h);
    tw_ui_configure(&a.config, w, h);

    static MachOImage img{};
    if (macho_load(a.macho.c_str(), &img) != 0) { LOGE("cannot load %s", a.macho.c_str()); return; }
    if (access((a.root + "/../selftest").c_str(), F_OK) == 0) tw_selftest();

    const char *argv[] = {"Tiny Wings", nullptr};
    const char *empty[] = {nullptr};
    macho_run_initializers(&img, 1, (char **)argv, (char **)empty, (char **)empty);
    int rc = macho_call_main(&img, 1, (char **)argv, (char **)empty, (char **)empty);
    LOGI("main returned %d", rc);
}

} // namespace

extern "C" void tw_start(const char *root, const char *macho, const TwConfig *config, ANativeWindow *window) {
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        if (g_failed) {
            ANativeWindow_release(window);
            tw_java_start_failed();
            return;
        }
        if (g_started) {
            /* New activity over a running game: only the surface changed. */
            Event e;
            e.type = TW_EVENT_SURFACE;
            e.window = window;
            g_events.push_back(e);
            if (g_looper) ALooper_wake(g_looper);
            return;
        }
        g_started = true;
    }
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 8U * 1024U * 1024U);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t thread;
    pthread_create(&thread, &attr, [](void *raw) -> void * {
        std::unique_ptr<StartArgs> a((StartArgs *)raw);
        pthread_setname_np(pthread_self(), "Game");
        run_game(*a);
        /* The game's main never returns while the game works. */
        {
            std::lock_guard<std::mutex> lk(g_mutex);
            g_failed = true;
            g_looper = nullptr;
            for (Event &e : g_events) if (e.done) *e.done = true;
            g_events.clear();
            g_done_cv.notify_all();
        }
        tw_java_start_failed();
        return nullptr;
    }, new StartArgs{root, macho, *config, window});
    pthread_attr_destroy(&attr);
}

extern "C" void tw_post_event(int type, int id, float x, float y, ANativeWindow *window, const char *text, int wait_ms) {
    std::unique_lock<std::mutex> lk(g_mutex);
    if (!g_started || g_failed) return;
    if (type == TW_EVENT_TOUCH_MOVE && !g_events.empty()) {
        Event &last = g_events.back();
        if (last.type == type && last.id == id) { last.x = x; last.y = y; return; }
    }
    Event e;
    e.type = type; e.id = id; e.x = x; e.y = y; e.window = window;
    if (text) e.text = text;
    std::shared_ptr<bool> done;
    if (wait_ms > 0) e.done = done = std::make_shared<bool>(false);
    g_events.push_back(e);
    if (g_looper) ALooper_wake(g_looper);
    if (done && !g_done_cv.wait_for(lk, std::chrono::milliseconds(wait_ms), [&] { return *done; })) {
        LOGE("event %d not handled within %d ms", type, wait_ms);
    }
}

extern "C" void tw_run_frame_loop(void (*handle)(int, int, float, float, ANativeWindow *, const char *),
                                  void (*frame)(double)) {
    /* The game steps its physics at 60 Hz, so faster displays skip vsyncs. */
    const double period = 1.0 / 60.0;
    double last = 0, due = 0;
    AChoreographer *choreographer = AChoreographer_getInstance();
    for (;;) {
        if (!g_vsync_requested) {
            g_vsync_requested = true;
            AChoreographer_postFrameCallback64(choreographer, on_vsync, nullptr);
        }
        ALooper_pollOnce(100, nullptr, nullptr, nullptr);

        for (;;) {
            Event e;
            {
                std::lock_guard<std::mutex> lk(g_mutex);
                if (g_events.empty()) break;
                e = g_events.front();
                g_events.pop_front();
            }
            void *pool = oh2_rt_autorelease_push();
            handle(e.type, e.id, e.x, e.y, e.window, e.text.c_str());
            oh2_rt_autorelease_pop(pool);
            if (e.done) {
                std::lock_guard<std::mutex> lk(g_mutex);
                *e.done = true;
                g_done_cv.notify_all();
            }
        }

        double now = g_vsync;
        g_vsync = 0;
        if (now == 0 || now < due - 0.002) continue;
        /* A display close to 60 Hz sets the pace itself. On others the average has to be 60. */
        bool own_pace = fabs(now - last - period) < 0.0015;
        due = own_pace ? now + period : std::max(due + period, now);
        last = now;
        void *pool = oh2_rt_autorelease_push();
        frame(now);
        oh2_rt_autorelease_pop(pool);
    }
}
