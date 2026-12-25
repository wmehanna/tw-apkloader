/*
 * objc_runtime.cpp: Objective-C dispatch, ARC/autoreleasepool,
 * @synchronized, Apple Blocks (_Block_copy/release), and GCD libdispatch stubs.
 */

#include "oh2_runtime.h"
#include "../loader/macho_loader.h"

#include <cstdlib>
#include <cstring>
#include <ctime>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <pthread.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

extern "C" {
void oh2_objc_msgSend(void);
void oh2_objc_msgSendSuper2(void);
void oh2_objc_msgSend_stret(void);
}

/* ============================================================================
 * 1. Real @synchronized recursive per-object lock table
 * ============================================================================ */
namespace {

static std::mutex g_sync_table_mutex;
static std::unordered_map<const void *, pthread_mutex_t *> g_sync_object_locks;

static pthread_mutex_t *get_or_create_sync_lock(const void *obj) {
    std::lock_guard<std::mutex> lk(g_sync_table_mutex);
    auto it = g_sync_object_locks.find(obj);
    if (it != g_sync_object_locks.end()) return it->second;

    pthread_mutex_t *m = (pthread_mutex_t *)calloc(1, sizeof(pthread_mutex_t));
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(m, &attr);
    pthread_mutexattr_destroy(&attr);
    g_sync_object_locks[obj] = m;
    return m;
}

/* ============================================================================
 * 2. Thread-local NSAutoreleasePool stack & ARC retain/release (POD, zero-alloc)
 * ============================================================================ */
struct FastArpState {
    void   **objs;
    uint32_t count;
    uint32_t cap;
    uint32_t depth;
};

static thread_local FastArpState tl_arp = {nullptr, 0, 0, 0};

/* ============================================================================
 * 3. Blocks (_Block_copy / _Block_release)
 * ============================================================================ */
enum {
    OH2_BLOCK_DEALLOCATING     = 0x0001,
    OH2_BLOCK_REFCOUNT_MASK    = 0xfffe,
    OH2_BLOCK_NEEDS_FREE       = (1 << 24),
    OH2_BLOCK_HAS_COPY_DISPOSE = (1 << 25),
    OH2_BLOCK_IS_GLOBAL        = (1 << 28),
};

struct DarwinBlockDescBasic {
    uintptr_t reserved;
    uintptr_t size;
};

struct DarwinBlockDescCopy {
    uintptr_t reserved;
    uintptr_t size;
    void (*copy_helper)(void *dst, const void *src);
    void (*dispose_helper)(const void *src);
};

struct DarwinBlockLayout {
    void    *isa;
    int32_t  flags;
    int32_t  reserved;
    void   (*invoke)(void *, ...);
    DarwinBlockDescBasic *descriptor;
};

struct DarwinBlockByref {
    void             *isa;
    DarwinBlockByref *forwarding;
    volatile int32_t  flags;
    uint32_t          size;
};

struct DarwinBlockByrefKeepDispose {
    void             *isa;
    DarwinBlockByref *forwarding;
    volatile int32_t  flags;
    uint32_t          size;
    void (*byref_keep)(void *dst, void *src);
    void (*byref_dispose)(void *src);
};

/* ============================================================================
 * 4. Grand Central Dispatch (libdispatch) main & global queues + semaphores
 * ============================================================================ */
static uint8_t g_m2_main_queue_obj[64]   = {1};
static std::mutex g_main_q_mutex;
static std::deque<DarwinBlockLayout *> g_main_q_blocks;

/* A created or global queue: one worker, blocks run strictly in order. */
struct WorkQueue {
    std::mutex m;
    std::condition_variable cv;
    std::deque<DarwinBlockLayout *> blocks;
    std::recursive_mutex exec;
    std::unordered_map<const void *, void *> specifics;
    bool started = false;
};
struct QueueObject {
    void      *isa;
    WorkQueue *queue;
};
struct DelayedBlock {
    uint64_t           due_ns;
    void              *queue;
    DarwinBlockLayout *block;
};
static thread_local WorkQueue *tl_queue = nullptr;
static WorkQueue g_main_queue_state;   /* only its specifics are used */
static std::vector<DelayedBlock> g_delayed;

struct DarwinDispatchSemaM2 {
    pthread_mutex_t mtx;
    pthread_cond_t  cv;
    long            count;
};

} // namespace

extern "C" {

static void *oh2_Block_copy(const void *arg);
static void  oh2_Block_release(const void *arg);

static void *oh2_objc_retain(void *obj) {
    if (!obj) return nullptr;
    if (oh2_objc_is_block(obj)) {
        return oh2_Block_copy(obj);
    }
    if (oh2_objc_is_heap_object(obj)) {
        oh2_objc_add_refcount(obj, 1);
    }
    return obj;
}

static void oh2_objc_release(void *obj) {
    oh2_objc_release_object(obj);
}

static void *oh2_objc_autorelease(void *obj) {
    if (!obj) return nullptr;
    if (tl_arp.depth > 0) {
        if (__builtin_expect(tl_arp.count >= tl_arp.cap, 0)) {
            uint32_t new_cap = (tl_arp.cap == 0) ? 256u : (tl_arp.cap * 2u);
            void **nb = (void **)realloc(tl_arp.objs, (size_t)new_cap * sizeof(void *));
            if (!nb) return obj;
            tl_arp.objs = nb;
            tl_arp.cap = new_cap;
        }
        tl_arp.objs[tl_arp.count++] = obj;
    }
    return obj;
}

static void *oh2_objc_autoreleasePoolPush(void) {
    tl_arp.depth++;
    return (void *)(uintptr_t)(tl_arp.count + 1u);
}

static void oh2_objc_autoreleasePoolPop(void *pool_token) {
    if (tl_arp.depth > 0) tl_arp.depth--;
    uintptr_t tok = (uintptr_t)pool_token;
    if (tok == 0) return;
    uint32_t target = (uint32_t)(tok - 1u);
    if (__builtin_expect(tl_arp.count <= target, 1)) return;
    while (tl_arp.count > target) {
        void *obj = tl_arp.objs[--tl_arp.count];
        oh2_objc_release_object(obj);
    }
}

extern "C" void *oh2_rt_autorelease_push(void) {
    return oh2_objc_autoreleasePoolPush();
}

extern "C" void oh2_rt_autorelease_pop(void *pool_token) {
    oh2_objc_autoreleasePoolPop(pool_token);
}

extern "C" void *oh2_rt_autorelease_add(void *obj) {
    return oh2_objc_autorelease(obj);
}

static int oh2_objc_sync_enter(void *obj) {
    if (!obj) return 0;
    return pthread_mutex_lock(get_or_create_sync_lock(obj));
}

static int oh2_objc_sync_exit(void *obj) {
    if (!obj) return 0;
    return pthread_mutex_unlock(get_or_create_sync_lock(obj));
}

static void *oh2_Block_copy(const void *arg) {
    if (!arg) return nullptr;
    const DarwinBlockLayout *src = (const DarwinBlockLayout *)arg;
    if (src->flags & OH2_BLOCK_IS_GLOBAL) {
        return const_cast<void *>(arg);
    }
    if (src->flags & OH2_BLOCK_NEEDS_FREE) {
        __atomic_fetch_add((int32_t *)&src->flags, 2, __ATOMIC_RELAXED);
        return const_cast<void *>(arg);
    }
    size_t sz = (src->descriptor && src->descriptor->size >= sizeof(DarwinBlockLayout) &&
                 src->descriptor->size < 65536)
                ? (size_t)src->descriptor->size
                : 128;
    DarwinBlockLayout *copy = (DarwinBlockLayout *)malloc(sz);
    if (!copy) return nullptr;
    memcpy(copy, src, sz);
    copy->isa = oh2_objc_get_malloc_block_isa();
    copy->flags = (src->flags & ~OH2_BLOCK_REFCOUNT_MASK) | OH2_BLOCK_NEEDS_FREE | 2;
    if ((src->flags & OH2_BLOCK_HAS_COPY_DISPOSE) && src->descriptor) {
        const DarwinBlockDescCopy *dc = (const DarwinBlockDescCopy *)src->descriptor;
        if (dc->copy_helper) {
            dc->copy_helper(copy, src);
        }
    }
    return copy;
}

static void oh2_Block_release(const void *arg) {
    if (!arg) return;
    DarwinBlockLayout *b = (DarwinBlockLayout *)const_cast<void *>(arg);
    if (b->flags & OH2_BLOCK_IS_GLOBAL) return;
    if (!(b->flags & OH2_BLOCK_NEEDS_FREE)) return;

    int32_t prev = __atomic_fetch_sub(&b->flags, 2, __ATOMIC_ACQ_REL);
    int32_t rc = prev & OH2_BLOCK_REFCOUNT_MASK;
    if (rc <= 2) {
        if ((b->flags & OH2_BLOCK_HAS_COPY_DISPOSE) && b->descriptor) {
            const DarwinBlockDescCopy *dc = (const DarwinBlockDescCopy *)b->descriptor;
            if (dc->dispose_helper) {
                dc->dispose_helper(b);
            }
        }
        free(b);
    }
}

static void oh2_Block_object_assign(void *dstAddr, const void *object, int flags) {
    if (!dstAddr) return;
    if (!object) {
        *(void **)dstAddr = nullptr;
        return;
    }
    const int kind = flags & 0x1f;
    if (kind == 7) { /* BLOCK_FIELD_IS_BLOCK */
        *(void **)dstAddr = oh2_Block_copy(object);
    } else if (kind == 3) { /* BLOCK_FIELD_IS_OBJECT */
        *(void **)dstAddr = (flags & 0x80)
                                ? const_cast<void *>(object)
                                : oh2_objc_retain(const_cast<void *>(object));
    } else if (kind == 8) { /* BLOCK_FIELD_IS_BYREF */
        DarwinBlockByref *src_byref = ((DarwinBlockByref *)const_cast<void *>(object))->forwarding;
        if (!src_byref) src_byref = (DarwinBlockByref *)const_cast<void *>(object);
        if ((src_byref->flags & OH2_BLOCK_NEEDS_FREE) == 0) {
            size_t bsz = (src_byref->size >= sizeof(DarwinBlockByref) && src_byref->size < 65536)
                             ? (size_t)src_byref->size
                             : sizeof(DarwinBlockByrefKeepDispose);
            DarwinBlockByref *copy = (DarwinBlockByref *)malloc(bsz);
            if (copy) {
                memcpy(copy, src_byref, bsz);
                copy->forwarding = copy;
                src_byref->forwarding = copy;
                copy->flags = (src_byref->flags & ~OH2_BLOCK_REFCOUNT_MASK) | OH2_BLOCK_NEEDS_FREE | 2;
                if ((src_byref->flags & OH2_BLOCK_HAS_COPY_DISPOSE) &&
                    bsz >= sizeof(DarwinBlockByrefKeepDispose)) {
                    auto *kd = (DarwinBlockByrefKeepDispose *)src_byref;
                    if (kd->byref_keep) kd->byref_keep(copy, src_byref);
                }
                *(void **)dstAddr = copy;
            } else {
                *(void **)dstAddr = src_byref;
            }
        } else {
            __atomic_fetch_add(&src_byref->flags, 2, __ATOMIC_RELAXED);
            *(void **)dstAddr = src_byref;
        }
    } else {
        *(const void **)dstAddr = object;
    }
}

static void oh2_Block_object_dispose(const void *object, int flags) {
    if (!object) return;
    const int kind = flags & 0x1f;
    if (kind == 7) { /* BLOCK_FIELD_IS_BLOCK */
        oh2_Block_release(object);
    } else if (kind == 3) { /* BLOCK_FIELD_IS_OBJECT */
        if (!(flags & 0x80)) {
            oh2_objc_release(const_cast<void *>(object));
        }
    } else if (kind == 8) { /* BLOCK_FIELD_IS_BYREF */
        DarwinBlockByref *byref = ((DarwinBlockByref *)const_cast<void *>(object))->forwarding;
        if (!byref) byref = (DarwinBlockByref *)const_cast<void *>(object);
        if (byref->flags & OH2_BLOCK_NEEDS_FREE) {
            int32_t prev = __atomic_fetch_sub(&byref->flags, 2, __ATOMIC_ACQ_REL);
            if ((prev & OH2_BLOCK_REFCOUNT_MASK) <= 2) {
                if ((byref->flags & OH2_BLOCK_HAS_COPY_DISPOSE) &&
                    byref->size >= sizeof(DarwinBlockByrefKeepDispose)) {
                    auto *kd = (DarwinBlockByrefKeepDispose *)byref;
                    if (kd->byref_dispose) kd->byref_dispose(byref);
                }
                free(byref);
            }
        }
    }
}

static void *imp_block_copy_or_retain(void *self, const char *sel) {
    (void)sel;
    return oh2_Block_copy(self);
}

static void imp_block_release(void *self, const char *sel) {
    (void)sel;
    oh2_Block_release(self);
}

static void *imp_global_block_retain(void *self, const char *sel) {
    (void)sel;
    return self;
}

static void imp_global_block_release(void *self, const char *sel) {
    (void)self;
    (void)sel;
}

static void run_owned_block(DarwinBlockLayout *b) {
    void *pool = oh2_objc_autoreleasePoolPush();
    if (b->invoke) b->invoke(b);
    oh2_Block_release(b);
    oh2_objc_autoreleasePoolPop(pool);
}

static bool is_main_queue(const void *queue) {
    static void *main_q_sym = darwin_resolve_symbol(nullptr, "__dispatch_main_q");
    return queue == g_m2_main_queue_obj || queue == main_q_sym;
}

/* Runs everything queued so far; caller holds q->exec. */
static void drain_queue_locked(WorkQueue *q) {
    for (;;) {
        DarwinBlockLayout *b;
        {
            std::lock_guard<std::mutex> lk(q->m);
            if (q->blocks.empty()) return;
            b = q->blocks.front();
            q->blocks.pop_front();
        }
        run_owned_block(b);
    }
}

static void *queue_worker(void *arg) {
    WorkQueue *q = (WorkQueue *)arg;
    tl_queue = q;
    for (;;) {
        {
            std::unique_lock<std::mutex> lk(q->m);
            q->cv.wait(lk, [q] { return !q->blocks.empty(); });
        }
        std::lock_guard<std::recursive_mutex> ex(q->exec);
        drain_queue_locked(q);
    }
    return nullptr;
}

static void *new_queue(void) {
    QueueObject *o = (QueueObject *)oh2_objc_alloc_instance(
        oh2_objc_ensure_class("OS_dispatch_queue", "NSObject"), sizeof(QueueObject));
    if (!o) return nullptr;
    o->queue = new WorkQueue();
    oh2_objc_mark_immortal(o);
    return o;
}

static void *oh2_dispatch_get_global_queue(long identifier, unsigned long flags) {
    (void)identifier; (void)flags;
    static void *global = new_queue();
    return global;
}

static void *oh2_dispatch_queue_create(const char *label, const void *attr) {
    (void)label; (void)attr;
    return new_queue();
}

static void oh2_dispatch_queue_set_specific(void *queue, const void *key, void *value, void *destructor) {
    (void)destructor;
    WorkQueue *q = is_main_queue(queue) ? &g_main_queue_state : ((QueueObject *)queue)->queue;
    std::lock_guard<std::mutex> lk(q->m);
    q->specifics[key] = value;
}

static void *oh2_dispatch_get_specific(const void *key) {
    WorkQueue *q = tl_queue ? tl_queue : (oh2_is_ios_main_thread() ? &g_main_queue_state : nullptr);
    if (!q) return nullptr;
    std::lock_guard<std::mutex> lk(q->m);
    auto it = q->specifics.find(key);
    return it == q->specifics.end() ? nullptr : it->second;
}

static uint64_t oh2_dispatch_time(uint64_t when, int64_t delta) {
    if (when == ~0ULL) return ~0ULL;
    uint64_t base = when;
    if (base == 0ULL) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        base = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
    }
    if (delta < 0) {
        uint64_t sub = (uint64_t)(-delta);
        return (base > sub) ? (base - sub) : 0ULL;
    }
    return base + (uint64_t)delta;
}

static void enqueue_owned_block(void *queue, DarwinBlockLayout *b) {
    if (!queue || is_main_queue(queue)) {
        std::lock_guard<std::mutex> lk(g_main_q_mutex);
        g_main_q_blocks.push_back(b);
        return;
    }
    WorkQueue *q = ((QueueObject *)queue)->queue;
    std::lock_guard<std::mutex> lk(q->m);
    q->blocks.push_back(b);
    if (!q->started) {
        pthread_t th;
        q->started = pthread_create(&th, nullptr, queue_worker, q) == 0;
        if (q->started) pthread_detach(th);
    }
    q->cv.notify_one();
}

static void oh2_dispatch_async(void *queue, void *block) {
    DarwinBlockLayout *b = (DarwinBlockLayout *)oh2_Block_copy(block);
    if (b) enqueue_owned_block(queue, b);
}

static void oh2_dispatch_sync(void *queue, void *block) {
    DarwinBlockLayout *b = (DarwinBlockLayout *)block;
    if (!b || !b->invoke) return;
    if (!queue || is_main_queue(queue)) {
        b->invoke(b);
        return;
    }
    /* Like libdispatch: run on the calling thread, after everything already queued. */
    WorkQueue *q = ((QueueObject *)queue)->queue;
    std::lock_guard<std::recursive_mutex> ex(q->exec);
    WorkQueue *outer = tl_queue;
    tl_queue = q;
    if (outer != q) drain_queue_locked(q);
    b->invoke(b);
    tl_queue = outer;
}

static void oh2_dispatch_once_f(int64_t *predicate, void *context, void (*function)(void *)) {
    if (!predicate || !function) return;
    int64_t expected = 0;
    if (__atomic_compare_exchange_n(predicate, &expected, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        function(context);
        __atomic_store_n(predicate, ~0LL, __ATOMIC_RELEASE);
        return;
    }
    while (__atomic_load_n(predicate, __ATOMIC_ACQUIRE) != ~0LL) usleep(200);
}

static void oh2_dispatch_once(int64_t *predicate, void *block) {
    if (block) oh2_dispatch_once_f(predicate, block, (void (*)(void *))((DarwinBlockLayout *)block)->invoke);
}

static void promote_due_blocks(void) {
    uint64_t now = oh2_dispatch_time(0, 0);
    std::vector<DelayedBlock> due;
    {
        std::lock_guard<std::mutex> lk(g_main_q_mutex);
        for (size_t i = 0; i < g_delayed.size();) {
            if (g_delayed[i].due_ns <= now) {
                due.push_back(g_delayed[i]);
                g_delayed.erase(g_delayed.begin() + (long)i);
            } else {
                ++i;
            }
        }
    }
    for (DelayedBlock &d : due) enqueue_owned_block(d.queue, d.block);
}

void oh2_dispatch_drain_main_queue(void) {
    promote_due_blocks();
    size_t budget;
    {
        /* Only what is queued now: a block that re-queues itself waits a turn. */
        std::lock_guard<std::mutex> lk(g_main_q_mutex);
        budget = g_main_q_blocks.size();
    }
    while (budget-- > 0) {
        DarwinBlockLayout *b = nullptr;
        {
            std::lock_guard<std::mutex> lk(g_main_q_mutex);
            if (g_main_q_blocks.empty()) break;
            b = g_main_q_blocks.front();
            g_main_q_blocks.pop_front();
        }
        if (b->invoke) b->invoke(b);
        oh2_Block_release(b);
    }
}

static void oh2_dispatch_after(uint64_t when, void *queue, void *block) {
    DarwinBlockLayout *b = (DarwinBlockLayout *)oh2_Block_copy(block);
    if (!b) return;
    std::lock_guard<std::mutex> lk(g_main_q_mutex);
    g_delayed.push_back({when, queue, b});
}

/* ARC entry points. */
static void *arc_retainAutorelease(void *obj) { return oh2_objc_autorelease(oh2_objc_retain(obj)); }
static void *arc_unsafeClaim(void *obj) { return obj; }
static void *arc_retainBlock(void *b) { return oh2_Block_copy(b); }
static void arc_storeStrong(void **slot, void *obj) {
    if (!slot) return;
    oh2_objc_retain(obj);
    void *old = *slot;
    *slot = obj;
    oh2_objc_release(old);
}
static void *arc_storeWeak(void **slot, void *obj) { return oh2_objc_weak_store(slot, obj, 1); }
static void arc_destroyWeak(void **slot) { oh2_objc_weak_store(slot, nullptr, 1); }
static void *arc_loadWeak(void **slot) { return oh2_objc_autorelease(oh2_objc_weak_load_retained(slot)); }

void oh2_m2_register_objc_runtime(void) {
    oh2_symbol_register_override("_objc_autoreleaseReturnValue",             (void *)&oh2_objc_autorelease);
    oh2_symbol_register_override("_objc_retainAutoreleasedReturnValue",      (void *)&oh2_objc_retain);
    oh2_symbol_register_override("_objc_unsafeClaimAutoreleasedReturnValue", (void *)&arc_unsafeClaim);
    oh2_symbol_register_override("_objc_retainAutorelease",                  (void *)&arc_retainAutorelease);
    oh2_symbol_register_override("_objc_retainAutoreleaseReturnValue",       (void *)&arc_retainAutorelease);
    oh2_symbol_register_override("_objc_retainBlock",                        (void *)&arc_retainBlock);
    oh2_symbol_register_override("_objc_storeStrong",                        (void *)&arc_storeStrong);
    oh2_symbol_register_override("_objc_storeWeak",                          (void *)&arc_storeWeak);
    oh2_symbol_register_override("_objc_destroyWeak",                        (void *)&arc_destroyWeak);
    oh2_symbol_register_override("_objc_loadWeak",                           (void *)&arc_loadWeak);
    oh2_symbol_register_override("_objc_loadWeakRetained",                   (void *)&oh2_objc_weak_load_retained);
    oh2_symbol_register_override("_dispatch_once",                           (void *)&oh2_dispatch_once);
    oh2_symbol_register_override("_dispatch_queue_set_specific",             (void *)&oh2_dispatch_queue_set_specific);
    oh2_symbol_register_override("_dispatch_get_specific",                   (void *)&oh2_dispatch_get_specific);

    oh2_symbol_register_override("_objc_msgSend",                  (void *)&oh2_objc_msgSend);
    oh2_symbol_register_override("_objc_msgSendSuper2",            (void *)&oh2_objc_msgSendSuper2);
    oh2_symbol_register_override("_objc_retain",                   (void *)&oh2_objc_retain);
    oh2_symbol_register_override("_objc_release",                  (void *)&oh2_objc_release);
    oh2_symbol_register_override("_objc_autorelease",              (void *)&oh2_objc_autorelease);
    oh2_symbol_register_override("_objc_autoreleasePoolPush",      (void *)&oh2_objc_autoreleasePoolPush);
    oh2_symbol_register_override("_objc_autoreleasePoolPop",       (void *)&oh2_objc_autoreleasePoolPop);
    oh2_symbol_register_override("_objc_sync_enter",               (void *)&oh2_objc_sync_enter);
    oh2_symbol_register_override("_objc_sync_exit",                (void *)&oh2_objc_sync_exit);

    oh2_symbol_register_override("__Block_copy",                   (void *)&oh2_Block_copy);
    oh2_symbol_register_override("__Block_release",                (void *)&oh2_Block_release);
    oh2_symbol_register_override("__Block_object_assign",          (void *)&oh2_Block_object_assign);
    oh2_symbol_register_override("__Block_object_dispose",         (void *)&oh2_Block_object_dispose);

    oh2_symbol_register_override("_dispatch_async",                (void *)&oh2_dispatch_async);
    oh2_symbol_register_override("_dispatch_sync",                 (void *)&oh2_dispatch_sync);
    oh2_symbol_register_override("_dispatch_after",                (void *)&oh2_dispatch_after);
    oh2_symbol_register_override("_dispatch_get_global_queue",     (void *)&oh2_dispatch_get_global_queue);
    oh2_symbol_register_override("_dispatch_queue_create",         (void *)&oh2_dispatch_queue_create);
    oh2_symbol_register_override("_dispatch_time",                 (void *)&oh2_dispatch_time);
    oh2_symbol_register_override("_dispatch_once_f",               (void *)&oh2_dispatch_once_f);

    oh2_objc_register_autorelease_hook(&oh2_objc_autorelease);

    oh2_objc_register_block_methods((void *)&imp_block_copy_or_retain,
                                    (void *)&imp_block_copy_or_retain,
                                    (void *)&imp_block_release,
                                    (void *)&imp_global_block_retain,
                                    (void *)&imp_global_block_release);
}

} /* extern "C" */
