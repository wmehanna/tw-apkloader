/* General Foundation classes: files, threads, run loops, numbers, dates, data,
   URLs, collections and strings. */

#include "oh2_runtime.h"
#include "ns_payload.h"
#include "../loader/macho_loader.h"
#include "../libc_wrapper/libc_wrapper.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <mutex>
#include <pthread.h>
#include <string>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

extern "C" {
void oh2_objc_msgSend(void);
void oh2_dispatch_drain_main_queue(void);
void *oh2_rt_autorelease_push(void);
void oh2_rt_autorelease_pop(void *pool_token);
void *oh2_rt_autorelease_add(void *obj);
void darwin_objc_arrayWithObjects(void);
}

#define DARWIN_DATE_EPOCH_OFFSET 978307200.0
#define OH2_MAIN_THREAD_MIN_STACK (8U * 1024U * 1024U)

namespace {

static std::mutex g_ns_mutex;
static void *g_ns_main_thread    = nullptr;
static void *g_ns_main_runloop   = nullptr;
static void *g_ns_user_defaults  = nullptr;
static pthread_t g_main_app_tid  = 0;
static thread_local void *tl_current_thread_obj = nullptr;

static void ns_retain(void *obj) { oh2_objc_retain_object(obj); }

struct M2TimerEntry {
    void        *timer_obj;
    void        *target;
    const char  *selector;
    void        *user_info;
    double       interval_sec;
    uint64_t     next_fire_ns;
    bool         repeats;
    bool         valid;
};
static std::mutex g_timer_mutex;
static std::vector<M2TimerEntry> g_timers;

static uint64_t mono_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void *m2_nstimer_scheduledTimer(void *cls, const char *sel, double interval,
                                       void *target, const char *aSelector,
                                       void *userInfo, uint8_t repeats) {
    (void)cls; (void)sel;
    void *t = oh2_objc_alloc_instance(oh2_objc_get_class("NSTimer"), sizeof(NSOpaquePayload));
    const char *isel = aSelector ? oh2_objc_intern_selector(aSelector) : nullptr;
    if (t) {
        ((NSOpaquePayload *)t)->target   = target;
        ((NSOpaquePayload *)t)->selector = isel;
        ((NSOpaquePayload *)t)->object   = userInfo;
    }
    double clamped = (interval < 0.0) ? 0.0 : interval;
    uint64_t fire_ns = mono_now_ns() + (uint64_t)(clamped * 1e9);
    std::lock_guard<std::mutex> lk(g_timer_mutex);
    g_timers.push_back({t, target, isel, userInfo, clamped, fire_ns, repeats != 0, true});
    return t;
}

static void m2_nstimer_invalidate(void *self, const char *sel) {
    (void)sel;
    if (!self) return;
    std::lock_guard<std::mutex> lk(g_timer_mutex);
    for (auto &te : g_timers) {
        if (te.timer_obj == self) te.valid = false;
    }
}

static void *m2_nstimer_userInfo(void *self, const char *sel) {
    (void)sel;
    return self ? ((NSOpaquePayload *)self)->object : nullptr;
}

static void m2_nsrl_addTimer(void *self, const char *sel, void *timer, void *mode) {
    (void)self; (void)sel; (void)timer; (void)mode;
}

static std::string cfstr_to_std(const void *obj) {
    if (!obj) return "";
    char scratch[1024];
    const char *s = darwin_cfstring_utf8(obj, scratch, sizeof(scratch));
    if (!s || strcmp(s, "(null)") == 0) return "";
    return s;
}

static void recursive_find_ci(const std::string &dir, const std::string &target_name,
                              std::string *out, int depth = 0) {
    if (!out->empty() || depth > 5) return;
    DIR *d = opendir(dir.c_str());
    if (!d) return;

    struct dirent *ent;
    std::vector<std::string> subdirs;
    while ((ent = readdir(d)) != nullptr) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        std::string full = dir + "/" + ent->d_name;
        if (strcasecmp(ent->d_name, target_name.c_str()) == 0) {
            *out = full;
            closedir(d);
            return;
        }
        struct stat st;
        if (stat(full.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            subdirs.push_back(full);
        }
    }
    closedir(d);

    for (const std::string &sd : subdirs) {
        recursive_find_ci(sd, target_name, out, depth + 1);
        if (!out->empty()) return;
    }
}

/* ============================================================================
 * NSBundle
 * ============================================================================ */
static void *m2_nsbundle_pathForResource(void *self, const char *sel, void *name_cf, void *type_cf) {
    (void)self; (void)sel;
    std::string name = cfstr_to_std(name_cf);
    std::string ext  = cfstr_to_std(type_cf);
    if (name.empty()) return nullptr;
    std::string filename = ext.empty() ? name : (name + "." + ext);

    std::string root = oh2_libc_wrapper_get_bundle_root();
    char direct_buf[1024];
    snprintf(direct_buf, sizeof(direct_buf), "%s/%s", root.c_str(), filename.c_str());
    char translated[1024];
    oh2_libc_wrapper_translate_path(direct_buf, translated, sizeof(translated));

    struct stat st;
    if (stat(translated, &st) == 0) {
        return oh2_objc_create_string(translated);
    }

    std::string found;
    recursive_find_ci(root, filename, &found, 0);
    return found.empty() ? nullptr : oh2_objc_create_string(found.c_str());
}

/* ============================================================================
 * NSFileManager
 * ============================================================================ */
static uint8_t m2_nsfm_fileExistsAtPath(void *self, const char *sel, void *path_cf) {
    (void)self; (void)sel;
    std::string p = cfstr_to_std(path_cf);
    if (p.empty()) return 0;
    char translated[1024];
    oh2_libc_wrapper_translate_path(p.c_str(), translated, sizeof(translated));
    struct stat st;
    return (stat(translated, &st) == 0) ? 1 : 0;
}

static void *m2_nsfm_contentsOfDirectory(void *self, const char *sel, void *path_cf, void **error_out) {
    (void)self; (void)sel;
    if (error_out) *error_out = nullptr;
    std::string p = cfstr_to_std(path_cf);
    if (p.empty()) return nullptr;
    char translated[1024];
    oh2_libc_wrapper_translate_path(p.c_str(), translated, sizeof(translated));

    DIR *d = opendir(translated);
    if (!d) return nullptr;
    std::vector<void *> items;
    struct dirent *ent;
    while ((ent = readdir(d)) != nullptr) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        items.push_back(oh2_objc_create_string(ent->d_name));
    }
    closedir(d);
    return oh2_objc_array_create(items.empty() ? nullptr : const_cast<const void **>(items.data()), items.size());
}

/* ============================================================================
 * NSThread
 * ============================================================================ */
struct ThreadStartCtx {
    void       *thread_obj;
    void       *target;
    const char *selector;
    void       *object;
};

static void *nsthread_trampoline(void *raw) {
    ThreadStartCtx *ctx = (ThreadStartCtx *)raw;
    tl_current_thread_obj = ctx->thread_obj;

    pthread_setname_np(pthread_self(), "NSThread");

    typedef void (*send_t)(void *, const char *, void *);
    ((send_t)oh2_objc_msgSend)(ctx->target, ctx->selector, ctx->object);
    delete ctx;
    return nullptr;
}

static void *m2_nsthread_mainThread(void *cls, const char *sel) {
    (void)cls; (void)sel;
    std::lock_guard<std::mutex> lk(g_ns_mutex);
    if (!g_ns_main_thread) {
        g_ns_main_thread = oh2_objc_alloc_instance(oh2_objc_get_class("NSThread"), sizeof(NSOpaquePayload));
        oh2_objc_mark_immortal(g_ns_main_thread);
        g_main_app_tid = pthread_self();
    }
    return g_ns_main_thread;
}

static void *m2_nsthread_currentThread(void *cls, const char *sel) {
    if (tl_current_thread_obj) return tl_current_thread_obj;
    return m2_nsthread_mainThread(cls, sel);
}

static void *m2_nsthread_initWithTarget(void *self, const char *sel, void *target, const char *selector, void *arg) {
    (void)sel;
    if (!self) return nullptr;
    NSOpaquePayload *p = (NSOpaquePayload *)self;
    p->target     = target;
    p->selector   = selector ? oh2_objc_intern_selector(selector) : nullptr;
    p->object     = arg;
    p->stack_size = OH2_MAIN_THREAD_MIN_STACK;
    return self;
}

static void m2_nsthread_setName(void *self, const char *sel, void *name_cf) {
    (void)self; (void)sel; (void)name_cf;
}

static void spawn_objc_thread(void *thread_obj, void *target, const char *selector, void *arg, size_t req_stack) {
    ThreadStartCtx *ctx = new ThreadStartCtx{thread_obj, target, selector, arg};
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    size_t stksz = std::max<size_t>(req_stack, OH2_MAIN_THREAD_MIN_STACK);
    pthread_attr_setstacksize(&attr, stksz);
    pthread_t th;
    int rc = pthread_create(&th, &attr, nsthread_trampoline, ctx);
    pthread_attr_destroy(&attr);
    if (rc == 0) {
        pthread_detach(th);
    } else {
        delete ctx;
    }
}

static void m2_nsthread_start(void *self, const char *sel) {
    (void)sel;
    if (!self) return;
    NSOpaquePayload *p = (NSOpaquePayload *)self;
    if (!p->target || !p->selector) return;
    spawn_objc_thread(self, p->target, p->selector, p->object, p->stack_size);
}

/* ============================================================================
 * NSRunLoop
 * ============================================================================ */
static void *m2_nsrl_mainRunLoop(void *cls, const char *sel) {
    (void)cls; (void)sel;
    std::lock_guard<std::mutex> lk(g_ns_mutex);
    if (!g_ns_main_runloop) {
        g_ns_main_runloop = oh2_objc_alloc_instance(oh2_objc_get_class("NSRunLoop"), sizeof(NSOpaquePayload));
        oh2_objc_mark_immortal(g_ns_main_runloop);
    }
    return g_ns_main_runloop;
}

/* The frame loop in tw_main.cpp already drives timers and queues. */
static void m2_nsrl_run(void *self, const char *sel) { (void)self; (void)sel; }

/* ============================================================================
 * NSCondition (real pthread_mutex_t + pthread_cond_t)
 * ============================================================================ */
struct NSConditionState {
    pthread_mutex_t mtx;
    pthread_cond_t  cv;
    std::string     name;
};
static std::mutex g_nscond_mtx;
static std::unordered_map<void *, NSConditionState *> g_nscond_map;

static NSConditionState *get_or_create_cond(void *obj) {
    if (!obj) return nullptr;
    std::lock_guard<std::mutex> lk(g_nscond_mtx);
    auto it = g_nscond_map.find(obj);
    if (it != g_nscond_map.end()) return it->second;
    auto *st = new NSConditionState();
    pthread_mutex_init(&st->mtx, nullptr);
    pthread_cond_init(&st->cv, nullptr);
    g_nscond_map[obj] = st;
    return st;
}

static void *m2_nscond_init(void *self, const char *sel) {
    (void)sel;
    get_or_create_cond(self);
    return self;
}

static void m2_nscond_dealloc(void *self, const char *sel) {
    (void)sel;
    if (!self) return;
    NSConditionState *st = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_nscond_mtx);
        auto it = g_nscond_map.find(self);
        if (it != g_nscond_map.end()) {
            st = it->second;
            g_nscond_map.erase(it);
        }
    }
    if (st) {
        pthread_cond_destroy(&st->cv);
        pthread_mutex_destroy(&st->mtx);
        delete st;
    }
}

static void *m2_nscond_name(void *self, const char *sel) {
    (void)sel;
    auto *st = get_or_create_cond(self);
    return (st && !st->name.empty()) ? oh2_objc_create_string(st->name.c_str()) : nullptr;
}

static void m2_nscond_setName(void *self, const char *sel, void *name_ns) {
    (void)sel;
    if (auto *st = get_or_create_cond(self)) st->name = cfstr_to_std(name_ns);
}

/* ============================================================================
 * NSUserDefaults
 * ============================================================================ */
static void *m2_nsud_standard(void *cls, const char *sel) {
    (void)cls; (void)sel;
    std::lock_guard<std::mutex> lk(g_ns_mutex);
    if (!g_ns_user_defaults) {
        g_ns_user_defaults = oh2_objc_alloc_instance(oh2_objc_get_class("NSUserDefaults"), sizeof(NSOpaquePayload));
        oh2_objc_mark_immortal(g_ns_user_defaults);
    }
    return g_ns_user_defaults;
}

/* ============================================================================
 * NSDate
 * ============================================================================ */
static double current_darwin_ref_secs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return ((double)ts.tv_sec + (double)ts.tv_nsec * 1e-9) - DARWIN_DATE_EPOCH_OFFSET;
}

static void *m2_nsdate_date(void *cls, const char *sel) {
    (void)cls; (void)sel;
    void *obj = oh2_objc_alloc_instance(oh2_objc_get_class("NSDate"), sizeof(NSOpaquePayload));
    if (obj) ((NSOpaquePayload *)obj)->date_ref = current_darwin_ref_secs();
    return oh2_rt_autorelease_add(obj);
}

static double m2_nsdate_timeIntervalSinceRef_cls(void *cls, const char *sel) {
    (void)cls; (void)sel;
    return current_darwin_ref_secs();
}

static double m2_nsdate_timeIntervalSinceRef_inst(void *self, const char *sel) {
    (void)sel;
    if (!self) return current_darwin_ref_secs();
    double r = ((NSOpaquePayload *)self)->date_ref;
    return (r != 0.0) ? r : current_darwin_ref_secs();
}

static double m2_nsdate_timeIntervalSinceNow(void *self, const char *sel) {
    double target = m2_nsdate_timeIntervalSinceRef_inst(self, sel);
    return target - current_darwin_ref_secs();
}

/* ============================================================================
 * NSNumber
 * ============================================================================ */
static void *make_nsnum(int64_t i64, double f64) {
    void *obj = oh2_objc_alloc_instance(oh2_objc_get_class("NSNumber"), sizeof(NSOpaquePayload));
    if (obj) {
        ((NSOpaquePayload *)obj)->num_i64 = i64;
        ((NSOpaquePayload *)obj)->num_f64 = f64;
    }
    return obj;
}

static void *m2_nsnum_int(void *cls, const char *sel, int32_t v) { (void)cls; (void)sel; return make_nsnum(v, (double)v); }
static void *m2_nsnum_ll(void *cls, const char *sel, int64_t v)  { (void)cls; (void)sel; return make_nsnum(v, (double)v); }
static void *m2_nsnum_short(void *cls, const char *sel, int16_t v) { (void)cls; (void)sel; return make_nsnum((int64_t)v, (double)v); }
static int32_t m2_nsnum_intVal(void *s, const char *sel)         { (void)sel; return s ? (int32_t)((NSOpaquePayload *)s)->num_i64 : 0; }
static int64_t m2_nsnum_llVal(void *s, const char *sel)          { (void)sel; return s ? ((NSOpaquePayload *)s)->num_i64 : 0; }
static double  m2_nsnum_dblVal(void *s, const char *sel)         { (void)sel; return s ? ((NSOpaquePayload *)s)->num_f64 : 0.0; }
static float   m2_nsnum_floatVal(void *s, const char *sel)       { (void)sel; return s ? (float)((NSOpaquePayload *)s)->num_f64 : 0.0f; }
static int8_t  m2_nsnum_charVal(void *s, const char *sel)        { (void)sel; return s ? (int8_t)((NSOpaquePayload *)s)->num_i64 : 0; }
static int16_t m2_nsnum_shortVal(void *s, const char *sel)       { (void)sel; return s ? (int16_t)((NSOpaquePayload *)s)->num_i64 : 0; }

/* ============================================================================
 * NSData (backed by toll-free oh2_objc_data_create / CFData!)
 * ============================================================================ */
static void *m2_nsdata_data(void *cls, const char *sel) {
    (void)cls; (void)sel;
    return oh2_objc_data_create("", 0);
}

static void *m2_nsdata_dataWithBytes(void *cls, const char *sel, const void *bytes, uint64_t len) {
    (void)cls; (void)sel;
    return oh2_objc_data_create(bytes, (size_t)len);
}

static void *m2_nsdata_dataWithContentsOfFile(void *cls, const char *sel, void *path_cf) {
    (void)cls; (void)sel;
    std::string p = cfstr_to_std(path_cf);
    if (p.empty()) return nullptr;
    FILE *fp = oh2_darwin_fopen(p.c_str(), "rb");
    if (!fp) return nullptr;
    oh2_darwin_fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    oh2_darwin_fseek(fp, 0, SEEK_SET);
    std::string buf;
    if (sz > 0) {
        buf.resize((size_t)sz);
        size_t got = oh2_darwin_fread(&buf[0], 1, (size_t)sz, fp);
        buf.resize(got);
    }
    oh2_darwin_fclose(fp);
    return oh2_objc_data_create(buf.data(), buf.size());
}

static void *m2_nsdata_dataWithContentsOpts(void *cls, const char *sel, void *path_cf, uint64_t opts, void **err) {
    (void)opts;
    if (err) *err = nullptr;
    return m2_nsdata_dataWithContentsOfFile(cls, sel, path_cf);
}

static uint64_t m2_nsdata_length(void *self, const char *sel) {
    (void)sel;
    return (uint64_t)oh2_objc_data_length(self);
}

static const void *m2_nsdata_bytes(void *self, const char *sel) {
    (void)sel;
    return oh2_objc_data_bytes(self);
}

static void m2_nsdata_getBytesRange(void *self, const char *sel, void *bytes, uint64_t location, uint64_t length) {
    (void)sel;
    const void *src = oh2_objc_data_bytes(self);
    size_t sz = oh2_objc_data_length(self);
    if (!bytes || !src || location > sz) return;
    size_t avail = sz - (size_t)location;
    size_t n = length < avail ? (size_t)length : avail;
    memcpy(bytes, (const uint8_t *)src + (size_t)location, n);
}

static void m2_nsdata_getBytesLength(void *self, const char *sel, void *bytes, uint64_t length) {
    (void)sel;
    const void *src = oh2_objc_data_bytes(self);
    size_t sz = oh2_objc_data_length(self);
    if (!bytes || !src) return;
    size_t n = length < sz ? (size_t)length : sz;
    memcpy(bytes, src, n);
}

/* ============================================================================
 * NSURL
 * ============================================================================ */
static void *m2_nsurl_fileURLWithPath(void *cls, const char *sel, void *path_cf) {
    (void)cls; (void)sel;
    std::string p = cfstr_to_std(path_cf);
    void *obj = oh2_objc_alloc_instance(oh2_objc_get_class("NSURL"), sizeof(NSOpaquePayload));
    if (obj) ((NSOpaquePayload *)obj)->str_val = new std::string(p);
    return obj;
}

static void *m2_nsurl_URLWithString(void *cls, const char *sel, void *str_cf) {
    (void)cls; (void)sel;
    std::string s = cfstr_to_std(str_cf);
    void *obj = oh2_objc_alloc_instance(oh2_objc_get_class("NSURL"), sizeof(NSOpaquePayload));
    if (obj) ((NSOpaquePayload *)obj)->str_val = new std::string(s);
    return obj;
}

static void *m2_nsurl_path(void *self, const char *sel) {
    (void)sel;
    if (!self) return oh2_objc_create_string("");
    NSOpaquePayload *p = (NSOpaquePayload *)self;
    return oh2_objc_create_string(p->str_val ? p->str_val->c_str() : "");
}

/* ============================================================================
 * NSString extra file / path / prefix / case helpers
 * ============================================================================ */

static void *m2_nsstring_stringWithContentsOfFile_enc(void *cls, const char *sel,
                                                      void *path_cf, uint64_t enc, void **err) {
    (void)cls; (void)sel; (void)enc;
    if (err) *err = nullptr;
    void *d = m2_nsdata_dataWithContentsOfFile(cls, sel, path_cf);
    if (!d) return nullptr;
    const char *bytes = (const char *)oh2_objc_data_bytes(d);
    size_t len = oh2_objc_data_length(d);
    return oh2_objc_create_string_len(bytes ? bytes : "", len);
}

static void *m2_nsstring_initWithContentsOfFile(void *self, const char *sel, void *path_cf) {
    (void)self;
    return m2_nsstring_stringWithContentsOfFile_enc(nullptr, sel, path_cf, 4, nullptr);
}

static void *m2_nsstring_lastPathComponent(void *self, const char *sel) {
    (void)sel;
    std::string s = cfstr_to_std(self);
    size_t pos = s.find_last_of('/');
    std::string res = (pos == std::string::npos) ? s : s.substr(pos + 1);
    return oh2_objc_create_string(res.c_str());
}

static void *m2_nsstring_deletingLast(void *self, const char *sel) {
    (void)sel;
    std::string s = cfstr_to_std(self);
    size_t pos = s.find_last_of('/');
    std::string res = (pos == std::string::npos) ? "" : s.substr(0, pos);
    return oh2_objc_create_string(res.c_str());
}

static void *m2_nsstring_pathExtension(void *self, const char *sel) {
    (void)sel;
    std::string s = cfstr_to_std(self);
    size_t slash = s.find_last_of('/');
    size_t dot   = s.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
        return oh2_objc_create_string("");
    }
    return oh2_objc_create_string(s.substr(dot + 1).c_str());
}

static void *m2_nsstring_lowercase(void *self, const char *sel) {
    (void)sel;
    std::string s = cfstr_to_std(self);
    for (char &c : s) c = (char)tolower((unsigned char)c);
    return oh2_objc_create_string(s.c_str());
}

static void *m2_nsstring_uppercase(void *self, const char *sel) {
    (void)sel;
    std::string s = cfstr_to_std(self);
    for (char &c : s) c = (char)toupper((unsigned char)c);
    return oh2_objc_create_string(s.c_str());
}

static uint8_t m2_nsstring_hasPrefix(void *self, const char *sel, void *pref_cf) {
    (void)sel;
    std::string s = cfstr_to_std(self);
    std::string p = cfstr_to_std(pref_cf);
    return (s.size() >= p.size() && s.compare(0, p.size(), p) == 0) ? 1 : 0;
}

static void *m2_nsstring_initWithCapacity(void *self, const char *sel, uint64_t cap) {
    (void)sel; (void)cap;
    return self;
}

static void *m2_nsobject_performSel0(void *self, const char *sel, const char *target_sel) {
    (void)sel;
    if (!self || !target_sel) return nullptr;
    typedef void *(*fn_t)(void *, const char *);
    return ((fn_t)oh2_objc_msgSend)(self, oh2_objc_intern_selector(target_sel));
}

static void *m2_nsobject_performSel1(void *self, const char *sel, const char *target_sel, void *obj) {
    (void)sel;
    if (!self || !target_sel) return nullptr;
    typedef void *(*fn_t)(void *, const char *, void *);
    return ((fn_t)oh2_objc_msgSend)(self, oh2_objc_intern_selector(target_sel), obj);
}

/* ============================================================================
 * NSArray / NSDictionary / NSSet (toll-free bridged where CF exists)
 * ============================================================================ */

static void *m2_nsarr_arrayWithCapacity(void *cls, const char *sel, uint64_t cap) {
    (void)cls; (void)sel; (void)cap;
    return oh2_rt_autorelease_add(oh2_objc_array_create(nullptr, 0));
}

static void *m2_nsarr_initWithCapacity(void *self, const char *sel, uint64_t cap) {
    (void)sel; (void)cap;
    typedef void *(*init_t)(void *, const char *);
    return ((init_t)oh2_objc_msgSend)(self, "init");
}

static void *m2_nsdict_dictWithCapacity(void *cls, const char *sel, uint64_t cap) {
    (void)cls; (void)sel; (void)cap;
    return oh2_rt_autorelease_add(oh2_objc_dict_create());
}

static void *m2_nsdict_initWithCapacity(void *self, const char *sel, uint64_t cap) {
    (void)sel; (void)cap;
    return self;
}

static void m2_nsdict_setValueForKey(void *self, const char *sel, void *val, void *key) {
    (void)sel;
    if (!self || !key) return;
    typedef void (*set_fn_t)(void *, const char *, void *, void *);
    ((set_fn_t)oh2_objc_msgSend)(self, "setObject:forKey:", val, key);
}

static void *m2_nsdict_valueForKey(void *self, const char *sel, void *key) {
    (void)sel;
    if (!self || !key) return nullptr;
    std::string k = cfstr_to_std(key);
    if (k.empty()) return nullptr;
    return oh2_objc_dict_get(self, k.c_str());
}

static void *m2_nsarr_arrayWithObjectsCount(void *cls, const char *sel, const void **objects, uint64_t count) {
    (void)cls; (void)sel;
    return oh2_objc_array_create(objects, (size_t)count);
}

static void *m2_nsarr_arrayWithObject(void *cls, const char *sel, void *obj) {
    (void)cls; (void)sel;
    const void *items[1] = { obj };
    return oh2_objc_array_create(obj ? items : nullptr, obj ? 1 : 0);
}

static void *m2_nsarr_firstObject(void *self, const char *sel) {
    (void)sel;
    return (oh2_objc_array_count(self) > 0) ? oh2_objc_array_get(self, 0) : nullptr;
}

static void *m2_nsarr_lastObject(void *self, const char *sel) {
    (void)sel;
    size_t c = oh2_objc_array_count(self);
    return (c > 0) ? oh2_objc_array_get(self, c - 1) : nullptr;
}

static uint64_t m2_nsdict_count(void *self, const char *sel) {
    (void)sel;
    return (uint64_t)oh2_objc_dict_count(self);
}

struct DarwinNSFastEnumState {
    uint64_t  state;
    void    **itemsPtr;
    uint64_t *mutationsPtr;
    uint64_t  extra[5];
};

static uint64_t g_fast_enum_mutations_dummy = 0;

static void *m2_nsset_init(void *self, const char *sel) {
    (void)sel;
    if (self) oh2_objc_set_add(self, nullptr);
    return self;
}

static void *m2_nsset_setWithObject(void *cls, const char *sel, void *item) {
    (void)cls; (void)sel;
    return oh2_objc_set_create(item ? &item : nullptr, item ? 1 : 0);
}

static uint64_t m2_nsset_count(void *self, const char *sel) {
    (void)sel;
    if (!self) return 0;
    NSOpaquePayload *p = (NSOpaquePayload *)self;
    if (p->set_objs) return (uint64_t)p->set_objs->size();
    return p->set_items ? (uint64_t)p->set_items->size() : 0ULL;
}

static void *m2_nsset_allObjects(void *self, const char *sel) {
    (void)sel;
    if (!self) return oh2_objc_array_create(nullptr, 0);
    NSOpaquePayload *p = (NSOpaquePayload *)self;
    if (!p->set_objs || p->set_objs->empty()) return oh2_objc_array_create(nullptr, 0);
    return oh2_objc_array_create((const void **)p->set_objs->data(), p->set_objs->size());
}

static void *m2_nsset_anyObject(void *self, const char *sel) {
    (void)sel;
    if (!self) return nullptr;
    NSOpaquePayload *p = (NSOpaquePayload *)self;
    if (!p->set_objs || p->set_objs->empty()) return nullptr;
    return (*p->set_objs)[0];
}

static uint8_t m2_nsset_containsObject(void *self, const char *sel, void *item) {
    (void)sel;
    if (!self || !item) return 0;
    NSOpaquePayload *p = (NSOpaquePayload *)self;
    if (!p->set_objs) return 0;
    for (void *v : *p->set_objs) {
        if (v == item) return 1;
    }
    return 0;
}

static void m2_nsset_addObject(void *self, const char *sel, void *item) {
    (void)sel;
    oh2_objc_set_add(self, item);
}

static void m2_nsset_removeObject(void *self, const char *sel, void *item) {
    (void)sel;
    if (!self || !item) return;
    NSOpaquePayload *p = (NSOpaquePayload *)self;
    if (!p->set_objs) return;
    auto it = std::find(p->set_objs->begin(), p->set_objs->end(), item);
    if (it == p->set_objs->end()) return;
    p->set_objs->erase(it);
    oh2_objc_release_object(item);
}

static void m2_nsset_removeAllObjects(void *self, const char *sel) {
    (void)sel;
    NSOpaquePayload *p = (NSOpaquePayload *)self;
    if (!p || !p->set_objs) return;
    std::vector<void *> old;
    old.swap(*p->set_objs);
    for (void *v : old) oh2_objc_release_object(v);
}

static uint64_t m2_nsset_countByEnumerating(void *self, const char *sel, DarwinNSFastEnumState *state,
                                            void **stackbuf, uint64_t len) {
    (void)sel;
    if (!self || !state || !stackbuf || len == 0) return 0;
    NSOpaquePayload *p = (NSOpaquePayload *)self;
    if (!p->set_objs || state->state >= p->set_objs->size()) return 0;
    size_t idx = (size_t)state->state;
    size_t avail = p->set_objs->size() - idx;
    size_t n = (avail < (size_t)len) ? avail : (size_t)len;
    for (size_t i = 0; i < n; ++i) {
        stackbuf[i] = (*p->set_objs)[idx + i];
    }
    state->state = (uint64_t)(idx + n);
    state->itemsPtr = stackbuf;
    state->mutationsPtr = &g_fast_enum_mutations_dummy;
    return (uint64_t)n;
}

static uint64_t m2_nsarr_countByEnumerating(void *self, const char *sel, DarwinNSFastEnumState *state,
                                            void **stackbuf, uint64_t len) {
    (void)sel;
    if (!self || !state || !stackbuf || len == 0) return 0;
    size_t total = oh2_objc_array_count(self);
    if (state->state >= total) return 0;
    size_t idx = (size_t)state->state;
    size_t avail = total - idx;
    size_t n = (avail < (size_t)len) ? avail : (size_t)len;
    for (size_t i = 0; i < n; ++i) {
        stackbuf[i] = oh2_objc_array_get(self, idx + i);
    }
    state->state = (uint64_t)(idx + n);
    state->itemsPtr = stackbuf;
    state->mutationsPtr = &g_fast_enum_mutations_dummy;
    return (uint64_t)n;
}

static void *m2_nsarr_objectAtIndexedSubscript(void *self, const char *sel, uint64_t idx) {
    (void)sel;
    if (!self) return nullptr;
    size_t n = oh2_objc_array_count(self);
    if (idx >= n) return nullptr;
    return oh2_objc_array_get(self, (size_t)idx);
}

static void *m2_nsdict_objectAtIndexedSubscript(void *self, const char *sel, void *key) {
    (void)sel;
    if (!self || !key) return nullptr;
    std::string k = cfstr_to_std(key);
    if (k.empty()) return nullptr;
    return oh2_objc_dict_get(self, k.c_str());
}

static uint64_t m2_nsenum_countByEnumerating(void *self, const char *sel, DarwinNSFastEnumState *state,
                                             void **stackbuf, uint64_t len) {
    (void)sel;
    if (!self || !state || !stackbuf || len == 0) return 0;
    NSOpaquePayload *p = (NSOpaquePayload *)self;
    if (!p->set_objs || state->state >= p->set_objs->size()) return 0;
    size_t idx = (size_t)state->state;
    size_t avail = p->set_objs->size() - idx;
    size_t n = (avail < (size_t)len) ? avail : (size_t)len;
    for (size_t i = 0; i < n; ++i) stackbuf[i] = (*p->set_objs)[idx + i];
    state->state = (uint64_t)(idx + n);
    state->itemsPtr = stackbuf;
    state->mutationsPtr = &g_fast_enum_mutations_dummy;
    return (uint64_t)n;
}

static void *m2_nsdata_dataWithBytesNoCopy(void *cls, const char *sel, const void *bytes,
                                           uint64_t len, uint8_t freeWhenDone) {
    (void)cls; (void)sel; (void)freeWhenDone;
    return oh2_objc_data_create(bytes, (size_t)len);
}

static void *m2_NSSearchPathForDirectoriesInDomains(uint64_t dir, uint64_t mask, uint8_t expand) {
    (void)mask; (void)expand;
    std::string base = oh2_libc_wrapper_get_bundle_root();
    std::string path = base + "/Documents";
    if (dir == 13) path = base + "/Library/Caches";
    else if (dir == 14) path = base + "/Library/Application Support";
    const void *p = oh2_objc_create_string(path.c_str());
    return oh2_objc_array_create(&p, 1);
}

} // namespace

static std::atomic<int> g_ios_main_set{0};
static pthread_t        g_ios_main_pthread{};

extern "C" void *darwin_objc_arrayWithObjects_impl(void *cls, const char *sel, void *firstObj, char *darwin_sp) {
    (void)cls; (void)sel;
    std::vector<void *> items;
    if (firstObj) items.push_back(firstObj);
    if (darwin_sp) {
        for (size_t i = 0; i < 64; ++i) {
            void *obj = *(void **)(darwin_sp + i * 8);
            if (!obj) break;
            items.push_back(obj);
        }
    }
    return oh2_objc_array_create(items.empty() ? nullptr : (const void **)items.data(), items.size());
}

extern "C" {

void oh2_set_ios_main_thread(void) {
    g_ios_main_pthread = pthread_self();
    g_ios_main_set.store(1);
}

int oh2_is_ios_main_thread(void) {
    if (g_ios_main_set.load()) {
        return pthread_equal(pthread_self(), g_ios_main_pthread) ? 1 : 0;
    }
    return (getpid() == gettid()) ? 1 : 0;
}

static void drain_due_timers_on_main_thread(void) {
    uint64_t now = mono_now_ns();
    std::vector<M2TimerEntry> due;
    {
        std::lock_guard<std::mutex> lk(g_timer_mutex);
        for (auto &te : g_timers) {
            if (!te.valid || !te.target || !te.selector) continue;
            if (now >= te.next_fire_ns) {
                due.push_back(te);
                if (te.repeats) {
                    uint64_t step = (uint64_t)((te.interval_sec > 0.001 ? te.interval_sec : 0.016) * 1e9);
                    te.next_fire_ns = now + step;
                } else {
                    te.valid = false;
                }
            }
        }
    }
    typedef void (*timer_cb_t)(void *, const char *, void *);
    for (const auto &te : due) {
        ((timer_cb_t)oh2_objc_msgSend)(te.target, te.selector, te.timer_obj);
    }
}

void oh2_runtime_drain_timers(void) {
    drain_due_timers_on_main_thread();
}

static void set_dealloc(void *obj) {
    NSOpaquePayload *p = (NSOpaquePayload *)obj;
    if (p->set_objs) for (void *v : *p->set_objs) oh2_objc_release_object(v);
    delete p->set_objs;
    p->set_objs = nullptr;
}

static std::vector<void *> *set_storage(void *obj) {
    NSOpaquePayload *p = (NSOpaquePayload *)obj;
    if (!p->set_objs) p->set_objs = new std::vector<void *>();
    oh2_objc_set_dealloc(obj, &set_dealloc);
    return p->set_objs;
}

void *oh2_objc_set_create(void *const *items, size_t count) {
    void *obj = oh2_objc_alloc_instance(oh2_objc_get_class("NSSet"), sizeof(NSOpaquePayload));
    if (!obj) return nullptr;
    set_storage(obj);
    for (size_t i = 0; items && i < count; ++i) oh2_objc_set_add(obj, items[i]);
    return obj;
}

void oh2_objc_set_add(void *set_obj, void *item) {
    if (!set_obj || !item) return;
    std::vector<void *> *v = set_storage(set_obj);
    if (std::find(v->begin(), v->end(), item) != v->end()) return;
    ns_retain(item);
    v->push_back(item);
}

/* ============================================================================
 * M5 Batch Foundation Additions
 * ============================================================================ */
static std::mutex g_mdata_mtx;
static std::unordered_map<void *, std::vector<uint8_t> *> g_mdata_map;

static std::vector<uint8_t> *get_mdata(void *obj, bool create) {
    if (!obj) return nullptr;
    std::lock_guard<std::mutex> lk(g_mdata_mtx);
    auto it = g_mdata_map.find(obj);
    if (it != g_mdata_map.end()) return it->second;
    if (!create) return nullptr;
    auto *v = new std::vector<uint8_t>();
    g_mdata_map[obj] = v;
    return v;
}

static double m5_nsdate_timeIntervalSince1970(void *self, const char *sel) {
    return m2_nsdate_timeIntervalSinceRef_inst(self, sel) + DARWIN_DATE_EPOCH_OFFSET;
}

static void *m5_nsnum_ulong(void *cls, const char *sel, unsigned long v) {
    (void)cls; (void)sel; return make_nsnum((int64_t)v, (double)v);
}
static void *m5_nsnum_ull(void *cls, const char *sel, unsigned long long v) {
    (void)cls; (void)sel; return make_nsnum((int64_t)v, (double)v);
}
static uint64_t m5_nsmdata_length(void *self, const char *sel) {
    (void)sel;
    if (auto *v = get_mdata(self, false)) return v->size();
    return (uint64_t)oh2_objc_data_length(self);
}
static const void *m5_nsmdata_bytes(void *self, const char *sel) {
    (void)sel;
    if (auto *v = get_mdata(self, false)) return v->data();
    return oh2_objc_data_bytes(self);
}
static void m5_nsmdata_appendBytes(void *self, const char *sel, const void *bytes, uint64_t len) {
    (void)sel;
    if (!bytes || len == 0) return;
    if (auto *v = get_mdata(self, true)) {
        const uint8_t *p = (const uint8_t *)bytes;
        v->insert(v->end(), p, p + (size_t)len);
    }
}
struct M5NSRange { uint64_t location; uint64_t length; };
static void *m5_nsstr_replaceOcc(void *self, const char *sel, void *tgt_ns, void *rep_ns) {
    (void)sel;
    std::string s = cfstr_to_std(self);
    std::string t = cfstr_to_std(tgt_ns);
    std::string r = cfstr_to_std(rep_ns);
    if (!t.empty()) {
        size_t pos = 0;
        while ((pos = s.find(t, pos)) != std::string::npos) {
            s.replace(pos, t.size(), r);
            pos += r.size();
        }
    }
    return oh2_objc_create_string(s.c_str());
}
static void *m5_nsstr_delPathExt(void *self, const char *sel) {
    (void)sel;
    std::string s = cfstr_to_std(self);
    size_t slash = s.find_last_of('/');
    size_t dot = s.find_last_of('.');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
        s.resize(dot);
    }
    return oh2_objc_create_string(s.c_str());
}
static void *m5_nsdict_dictWithObjKey(void *cls, const char *sel, void *obj, void *key) {
    (void)cls; (void)sel;
    void *d = oh2_objc_dict_create();
    std::string k = cfstr_to_std(key);
    if (!k.empty() && obj) oh2_objc_dict_set(d, k.c_str(), obj);
    return d;
}
static void *m5_nsdict_dictWithObjsKeysCount(void *cls, const char *sel, void *const *objs, void *const *keys, uint64_t cnt) {
    (void)cls; (void)sel;
    void *d = oh2_objc_dict_create();
    for (uint64_t i = 0; i < cnt && objs && keys; ++i) {
        std::string k = cfstr_to_std(keys[i]);
        if (!k.empty() && objs[i]) oh2_objc_dict_set(d, k.c_str(), objs[i]);
    }
    return d;
}
static void *m5_nsdict_subscript(void *self, const char *sel, void *key) {
    (void)sel;
    std::string k = cfstr_to_std(key);
    return (!k.empty()) ? oh2_objc_dict_get(self, k.c_str()) : nullptr;
}
static void *m5_nserr_errorWithDomain(void *cls, const char *sel, void *dom, int64_t code, void *ui) {
    (void)sel; (void)dom; (void)ui;
    void *e = oh2_objc_alloc_instance(cls, sizeof(NSOpaquePayload));
    if (e) ((NSOpaquePayload *)e)->num_i64 = code;
    return e;
}
static int64_t m5_nserr_code(void *self, const char *sel) {
    (void)sel;
    return self ? ((NSOpaquePayload *)self)->num_i64 : 0;
}
static void *m2_nserror_description(void *s, const char *sel) { (void)s; (void)sel; return oh2_objc_create_string("Error"); }
static uint8_t m5_ns_ret_yes(void *s, const char *sel) { (void)s; (void)sel; return 1; }
static void *m5_ns_ret_nil(void *s, const char *sel) { (void)s; (void)sel; return nullptr; }
static void m5_ns_noop(void *s, const char *sel) { (void)s; (void)sel; }
static void *m5_ns_singleton(void *c, const char *sel) {
    (void)sel;
    void *o = oh2_objc_alloc_instance(c, 64);
    oh2_objc_mark_immortal(o);
    return o;
}
static void *m5_nsop_mainQueue(void *cls, const char *sel) {
    (void)sel;
    static void *mq = nullptr;
    if (!mq) {
        mq = oh2_objc_alloc_instance(cls, 64);
        oh2_objc_mark_immortal(mq);
    }
    return mq;
}

/* NSAutoreleasePool */
static void *m2_nsarp_init(void *self, const char *sel) {
    (void)sel;
    if (self) {
        ((NSOpaquePayload *)self)->object = oh2_rt_autorelease_push();
    }
    return self;
}
static void m2_nsarp_dealloc(void *self, const char *sel) {
    (void)sel;
    if (self) {
        void *tok = ((NSOpaquePayload *)self)->object;
        ((NSOpaquePayload *)self)->object = nullptr;
        if (tok) oh2_rt_autorelease_pop(tok);
    }
}
/* NSURL / NSSet dealloc helpers */
static void m2_nsurl_dealloc(void *self, const char *sel) {
    (void)sel;
    if (self) {
        auto *p = (NSOpaquePayload *)self;
        delete p->str_val;
        p->str_val = nullptr;
    }
}
static void m2_nsset_dealloc(void *self, const char *sel) {
    (void)sel;
    if (self) {
        auto *p = (NSOpaquePayload *)self;
        delete p->set_objs;
        p->set_objs = nullptr;
        delete p->set_items;
        p->set_items = nullptr;
    }
}
void oh2_m2_register_ns_bridges(void) {
    /* NSBundle */
    oh2_objc_register_instance_method("NSBundle", "pathForResource:ofType:",             (void *)&m2_nsbundle_pathForResource);

    /* NSFileManager */
    oh2_objc_register_instance_method("NSFileManager", "fileExistsAtPath:",                  (void *)&m2_nsfm_fileExistsAtPath);
    oh2_objc_register_instance_method("NSFileManager", "contentsOfDirectoryAtPath:error:",   (void *)&m2_nsfm_contentsOfDirectory);

    /* NSThread */
    oh2_objc_register_class_method("NSThread",    "currentThread",                        (void *)&m2_nsthread_currentThread);
    oh2_objc_register_instance_method("NSThread", "initWithTarget:selector:object:",      (void *)&m2_nsthread_initWithTarget);
    oh2_objc_register_instance_method("NSThread", "setName:",                             (void *)&m2_nsthread_setName);
    oh2_objc_register_instance_method("NSThread", "start",                                (void *)&m2_nsthread_start);

    /* NSRunLoop */
    oh2_objc_register_class_method("NSRunLoop",       "mainRunLoop",       (void *)&m2_nsrl_mainRunLoop);
    oh2_objc_register_class_method("NSRunLoop",       "currentRunLoop",    (void *)&m2_nsrl_mainRunLoop);
    oh2_objc_register_instance_method("NSRunLoop",    "run",               (void *)&m2_nsrl_run);
    oh2_objc_register_instance_method("NSRunLoop",    "addTimer:forMode:", (void *)&m2_nsrl_addTimer);

    /* NSCondition */
    oh2_objc_register_instance_method("NSCondition",  "init",              (void *)&m2_nscond_init);
    oh2_objc_register_instance_method("NSCondition",  "dealloc",           (void *)&m2_nscond_dealloc);
    oh2_objc_register_instance_method("NSCondition",  "name",              (void *)&m2_nscond_name);
    oh2_objc_register_instance_method("NSCondition",  "setName:",          (void *)&m2_nscond_setName);

    /* NSTimer */
    oh2_objc_register_class_method("NSTimer",       "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:", (void *)&m2_nstimer_scheduledTimer);
    oh2_objc_register_class_method("NSTimer",       "timerWithTimeInterval:target:selector:userInfo:repeats:",          (void *)&m2_nstimer_scheduledTimer);
    oh2_objc_register_instance_method("NSTimer",    "invalidate",                                                     (void *)&m2_nstimer_invalidate);
    oh2_objc_register_instance_method("NSTimer",    "userInfo",                                                       (void *)&m2_nstimer_userInfo);

    /* NSUserDefaults */
    oh2_objc_register_class_method("NSUserDefaults",    "standardUserDefaults", (void *)&m2_nsud_standard);

    /* NSDate */
    oh2_objc_register_class_method("NSDate",    "date",                            (void *)&m2_nsdate_date);
    oh2_objc_register_class_method("NSDate",    "timeIntervalSinceReferenceDate",  (void *)&m2_nsdate_timeIntervalSinceRef_cls);
    oh2_objc_register_instance_method("NSDate", "timeIntervalSinceReferenceDate",  (void *)&m2_nsdate_timeIntervalSinceRef_inst);
    oh2_objc_register_instance_method("NSDate", "timeIntervalSinceNow",            (void *)&m2_nsdate_timeIntervalSinceNow);

    /* NSNumber */
    oh2_objc_register_class_method("NSNumber",    "numberWithInt:",      (void *)&m2_nsnum_int);
    oh2_objc_register_class_method("NSNumber",    "numberWithInteger:",  (void *)&m2_nsnum_ll);
    oh2_objc_register_class_method("NSNumber",    "numberWithLongLong:", (void *)&m2_nsnum_ll);
    oh2_objc_register_class_method("NSNumber",    "numberWithShort:",    (void *)&m2_nsnum_short);
    oh2_objc_register_instance_method("NSNumber", "intValue",            (void *)&m2_nsnum_intVal);
    oh2_objc_register_instance_method("NSNumber", "integerValue",        (void *)&m2_nsnum_llVal);
    oh2_objc_register_instance_method("NSNumber", "doubleValue",         (void *)&m2_nsnum_dblVal);
    oh2_objc_register_instance_method("NSNumber", "floatValue",          (void *)&m2_nsnum_floatVal);
    oh2_objc_register_instance_method("NSNumber", "charValue",           (void *)&m2_nsnum_charVal);
    oh2_objc_register_instance_method("NSNumber", "shortValue",          (void *)&m2_nsnum_shortVal);

    /* NSData */
    oh2_objc_register_class_method("NSData",    "data",                         (void *)&m2_nsdata_data);
    oh2_objc_register_class_method("NSData",    "dataWithBytes:length:",        (void *)&m2_nsdata_dataWithBytes);
    oh2_objc_register_class_method("NSData",    "dataWithBytesNoCopy:length:freeWhenDone:", (void *)&m2_nsdata_dataWithBytesNoCopy);
    oh2_objc_register_class_method("NSData",    "dataWithContentsOfFile:",      (void *)&m2_nsdata_dataWithContentsOfFile);
    oh2_objc_register_class_method("NSData",    "dataWithContentsOfFile:options:error:", (void *)&m2_nsdata_dataWithContentsOpts);
    oh2_objc_register_instance_method("NSData", "length",                       (void *)&m2_nsdata_length);
    oh2_objc_register_instance_method("NSData", "bytes",                        (void *)&m2_nsdata_bytes);
    oh2_objc_register_instance_method("NSData", "getBytes:range:",              (void *)&m2_nsdata_getBytesRange);
    oh2_objc_register_instance_method("NSData", "getBytes:length:",             (void *)&m2_nsdata_getBytesLength);

    /* NSURL */
    oh2_objc_register_class_method("NSURL",    "fileURLWithPath:", (void *)&m2_nsurl_fileURLWithPath);
    oh2_objc_register_class_method("NSURL",    "URLWithString:",   (void *)&m2_nsurl_URLWithString);
    oh2_objc_register_instance_method("NSURL", "path",             (void *)&m2_nsurl_path);

    /* NSString file/path/string helpers */
    oh2_objc_register_class_method("NSString",       "stringWithContentsOfFile:encoding:error:",     (void *)&m2_nsstring_stringWithContentsOfFile_enc);
    oh2_objc_register_instance_method("NSString", "initWithContentsOfFile:",                      (void *)&m2_nsstring_initWithContentsOfFile);
    oh2_objc_register_instance_method("NSString", "lastPathComponent",                            (void *)&m2_nsstring_lastPathComponent);
    oh2_objc_register_instance_method("NSString", "stringByDeletingLastPathComponent",            (void *)&m2_nsstring_deletingLast);
    oh2_objc_register_instance_method("NSString", "pathExtension",                                (void *)&m2_nsstring_pathExtension);
    oh2_objc_register_instance_method("NSString", "lowercaseString",                              (void *)&m2_nsstring_lowercase);
    oh2_objc_register_instance_method("NSString", "uppercaseString",                              (void *)&m2_nsstring_uppercase);
    oh2_objc_register_instance_method("NSString", "hasPrefix:",                                   (void *)&m2_nsstring_hasPrefix);
    oh2_objc_register_instance_method("NSMutableString", "initWithCapacity:",                     (void *)&m2_nsstring_initWithCapacity);

    /* NSObject performSelector helpers */
    oh2_objc_register_instance_method("NSObject", "performSelector:",                                            (void *)&m2_nsobject_performSel0);
    oh2_objc_register_instance_method("NSObject", "performSelector:withObject:",                                 (void *)&m2_nsobject_performSel1);

    /* NSArray / NSDictionary / NSSet extra methods */
    oh2_objc_register_class_method("NSMutableArray",      "arrayWithCapacity:",      (void *)&m2_nsarr_arrayWithCapacity);
    oh2_objc_register_instance_method("NSMutableArray",   "initWithCapacity:",       (void *)&m2_nsarr_initWithCapacity);
    oh2_objc_register_instance_method("NSDictionary",     "valueForKey:",        (void *)&m2_nsdict_valueForKey);
    oh2_objc_register_class_method("NSMutableDictionary", "dictionaryWithCapacity:", (void *)&m2_nsdict_dictWithCapacity);
    oh2_objc_register_instance_method("NSMutableDictionary", "initWithCapacity:",    (void *)&m2_nsdict_initWithCapacity);
    oh2_objc_register_instance_method("NSMutableDictionary", "setValue:forKey:",     (void *)&m2_nsdict_setValueForKey);
    oh2_objc_register_class_method("NSArray",             "arrayWithObject:",        (void *)&m2_nsarr_arrayWithObject);
    oh2_objc_register_class_method("NSArray",             "arrayWithObjects:",       (void *)&darwin_objc_arrayWithObjects);
    oh2_objc_register_class_method("NSArray",             "arrayWithObjects:count:", (void *)&m2_nsarr_arrayWithObjectsCount);
    oh2_objc_register_instance_method("NSArray",      "firstObject",      (void *)&m2_nsarr_firstObject);
    oh2_objc_register_instance_method("NSArray",      "lastObject",       (void *)&m2_nsarr_lastObject);
    oh2_objc_register_instance_method("NSArray",      "objectAtIndexedSubscript:", (void *)&m2_nsarr_objectAtIndexedSubscript);
    oh2_objc_register_instance_method("NSArray",      "countByEnumeratingWithState:objects:count:", (void *)&m2_nsarr_countByEnumerating);
    oh2_objc_register_instance_method("NSMutableArray", "objectAtIndexedSubscript:", (void *)&m2_nsarr_objectAtIndexedSubscript);
    oh2_objc_register_instance_method("NSDictionary", "count",            (void *)&m2_nsdict_count);
    oh2_objc_register_instance_method("NSMutableDictionary", "objectAtIndexedSubscript:", (void *)&m2_nsdict_objectAtIndexedSubscript);
    oh2_objc_register_instance_method("NSEnumerator", "countByEnumeratingWithState:objects:count:", (void *)&m2_nsenum_countByEnumerating);
    oh2_objc_register_class_method("NSSet",           "setWithObject:",   (void *)&m2_nsset_setWithObject);
    oh2_objc_register_instance_method("NSSet",        "init",             (void *)&m2_nsset_init);
    oh2_objc_register_instance_method("NSSet",        "count",            (void *)&m2_nsset_count);
    oh2_objc_register_instance_method("NSSet",        "allObjects",       (void *)&m2_nsset_allObjects);
    oh2_objc_register_instance_method("NSSet",        "anyObject",        (void *)&m2_nsset_anyObject);
    oh2_objc_register_instance_method("NSSet",        "containsObject:",  (void *)&m2_nsset_containsObject);
    oh2_objc_register_instance_method("NSSet",        "countByEnumeratingWithState:objects:count:", (void *)&m2_nsset_countByEnumerating);
    oh2_objc_register_class_method("NSMutableSet",    "setWithObject:",   (void *)&m2_nsset_setWithObject);
    oh2_objc_register_instance_method("NSMutableSet", "init",             (void *)&m2_nsset_init);
    oh2_objc_register_instance_method("NSMutableSet", "count",            (void *)&m2_nsset_count);
    oh2_objc_register_instance_method("NSMutableSet", "allObjects",       (void *)&m2_nsset_allObjects);
    oh2_objc_register_instance_method("NSMutableSet", "anyObject",        (void *)&m2_nsset_anyObject);
    oh2_objc_register_instance_method("NSMutableSet", "addObject:",       (void *)&m2_nsset_addObject);
    oh2_objc_register_instance_method("NSMutableSet", "removeObject:",    (void *)&m2_nsset_removeObject);
    oh2_objc_register_instance_method("NSMutableSet", "removeAllObjects", (void *)&m2_nsset_removeAllObjects);
    oh2_objc_register_instance_method("NSMutableSet", "containsObject:",  (void *)&m2_nsset_containsObject);
    oh2_objc_register_instance_method("NSMutableSet", "countByEnumeratingWithState:objects:count:", (void *)&m2_nsset_countByEnumerating);

    /* Foundation C path helpers mapped under bundle root */
    oh2_symbol_register_override("_NSSearchPathForDirectoriesInDomains", (void *)&m2_NSSearchPathForDirectoriesInDomains);

    /* M5 Batch Foundation Registrations */
    oh2_objc_register_instance_method("NSDate", "timeIntervalSince1970",          (void *)&m5_nsdate_timeIntervalSince1970);

    oh2_objc_register_class_method("NSNumber",    "numberWithUnsignedLong:",     (void *)&m5_nsnum_ulong);
    oh2_objc_register_class_method("NSNumber",    "numberWithUnsignedLongLong:", (void *)&m5_nsnum_ull);
    oh2_objc_register_class_method("NSNumber",    "numberWithUnsignedInteger:",  (void *)&m5_nsnum_ull);

    oh2_objc_register_class_method("NSMutableData",    "data",                            (void *)&m2_nsdata_data);
    oh2_objc_register_instance_method("NSMutableData", "length",                          (void *)&m5_nsmdata_length);
    oh2_objc_register_instance_method("NSMutableData", "bytes",                           (void *)&m5_nsmdata_bytes);
    oh2_objc_register_instance_method("NSMutableData", "appendBytes:length:",             (void *)&m5_nsmdata_appendBytes);

    oh2_objc_register_instance_method("NSString", "stringByReplacingOccurrencesOfString:withString:", (void *)&m5_nsstr_replaceOcc);
    oh2_objc_register_instance_method("NSString", "stringByDeletingPathExtension",                  (void *)&m5_nsstr_delPathExt);

    oh2_objc_register_instance_method("NSDictionary",   "objectForKeyedSubscript:",  (void *)&m5_nsdict_subscript);
    oh2_objc_register_class_method("NSDictionary",      "dictionaryWithObject:forKey:", (void *)&m5_nsdict_dictWithObjKey);
    oh2_objc_register_class_method("NSDictionary",      "dictionaryWithObjects:forKeys:count:", (void *)&m5_nsdict_dictWithObjsKeysCount);

    oh2_objc_register_class_method("NSError",    "errorWithDomain:code:userInfo:", (void *)&m5_nserr_errorWithDomain);
    oh2_objc_register_instance_method("NSError", "code",                           (void *)&m5_nserr_code);
    oh2_objc_register_instance_method("NSError", "localizedDescription",           (void *)&m2_nserror_description);

    oh2_objc_register_class_method("NSAssertionHandler", "currentHandler",         (void *)&m5_ns_singleton);
    oh2_objc_register_instance_method("NSAssertionHandler", "handleFailureInMethod:object:file:lineNumber:description:", (void *)&m5_ns_noop);
    oh2_objc_register_class_method("NSOperationQueue",   "currentQueue",           (void *)&m5_nsop_mainQueue);
    oh2_objc_register_instance_method("NSObject", "retainCount",                   (void *)&m5_ns_ret_yes);
    oh2_objc_register_instance_method("NSObject", "valueForKey:",                  (void *)&m5_ns_ret_nil);

    /* NSAutoreleasePool + dealloc cleanup for NSURL/NSSet */
    oh2_objc_register_instance_method("NSAutoreleasePool", "init",    (void *)&m2_nsarp_init);
    oh2_objc_register_instance_method("NSAutoreleasePool", "dealloc", (void *)&m2_nsarp_dealloc);
    oh2_objc_register_instance_method("NSURL",             "dealloc", (void *)&m2_nsurl_dealloc);
    oh2_objc_register_instance_method("NSSet",             "dealloc", (void *)&m2_nsset_dealloc);
    oh2_objc_register_instance_method("NSMutableSet",      "dealloc", (void *)&m2_nsset_dealloc);
}

} /* extern "C" */
