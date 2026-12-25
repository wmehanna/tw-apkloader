#include "macho_loader.h"

#include <ctype.h>
#include <cxxabi.h>
#include <dlfcn.h>
#include <math.h>
#include <net/if.h>
#include <netdb.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

/* External assembly & C variadic entry points (variadic_trampolines.S / variadic_wrappers.c) */
extern "C" {
void darwin_printf(void);
void darwin_fprintf(void);
void darwin_sprintf(void);
void darwin_snprintf(void);
void darwin_sprintf_chk(void);
void darwin_snprintf_chk(void);
void darwin_sscanf(void);
void darwin_NSLog(void);
void darwin_open(void);
void darwin_fcntl(void);
void darwin_ioctl(void);
void darwin_syscall(void);
int  darwin_vsnprintf_objc(char *out, size_t out_sz, const char *fmt, char *darwin_sp);

void darwin_objc_msgSend(void);
void darwin_objc_msgSendSuper2(void);
void darwin_objc_stringWithFormat(void);
void darwin_objc_appendFormat(void);

/* Unwind & Itanium C++ ABI symbols from -static-libstdc++ (libc++abi.a + libunwind.a) */
void _Unwind_Resume(void *exception_object);
int  __gxx_personality_v0(int version, int actions, uint64_t exception_class,
                          void *exception_object, void *context);
extern void *_ZTVN10__cxxabiv117__class_type_infoE;
extern void *_ZTVN10__cxxabiv120__si_class_type_infoE;
extern void *_ZTVN10__cxxabiv121__vmi_class_type_infoE;
}

/* ---- Objective-C and CFString memory layouts ---- */

struct DarwinMethodEntry {
    const char *name;
    const char *types;
    void       *imp;
};

struct DarwinMethodList {
    uint32_t entsizeAndFlags;
    uint32_t count;
    DarwinMethodEntry entries[1];
};

struct DarwinClassRO {
    uint32_t          flags;
    uint32_t          instanceStart;
    uint32_t          instanceSize;
    uint32_t          reserved;
    const uint8_t    *ivarLayout;
    const char       *name;
    DarwinMethodList *baseMethodList;
    void             *baseProtocols;
    void             *ivars;
    const uint8_t    *weakIvarLayout;
    void             *baseProperties;
};

/* Exact 40-byte Mach-O 64-bit objc_class structure */
struct DarwinObjCClass {
    DarwinObjCClass *isa;
    DarwinObjCClass *superclass;
    void            *cache_buckets;
    uint64_t         cache_mask_occupied;
    uint64_t         data_ptr; /* points to DarwinClassRO (low 3 bits flags) */
};

static_assert(sizeof(DarwinObjCClass) == 40, "DarwinObjCClass must be 40 bytes");
static_assert(sizeof(DarwinClassRO) == 72, "DarwinClassRO must be 72 bytes");

struct DarwinCategory {
    const char       *name;
    DarwinObjCClass  *cls;
    DarwinMethodList *instanceMethods;
    DarwinMethodList *classMethods;
    void             *protocols;
    void             *instanceProperties;
};

struct DarwinObjCSuper {
    void            *receiver;
    DarwinObjCClass *current_class;
};

/* Exact 32-byte Mach-O 64-bit __builtin___CFStringMakeConstantString structure */
struct DarwinCFString {
    void       *isa;
    uint32_t    flags;
    uint32_t    dynamic_tag;
    const char *cstr;
    uint64_t    length;
};

static_assert(sizeof(DarwinCFString) == 32, "DarwinCFString must be 32 bytes");

struct CGRect64 {
    double x;
    double y;
    double width;
    double height;
};

/*
 * Stored just before every heap object, so it can never overlap the instance
 * variables of a class the game defines.
 */
#define OH2_OBJC_HEAP_MAGIC       0x4F48324FU /* 'OH2O' */
#define OH2_OBJC_FLAG_IMMORTAL     1ULL
#define OH2_OBJC_FLAG_RECLAIMABLE  2ULL
#define OH2_OBJC_FLAG_DEALLOCATING 4ULL
#define OH2_OBJC_FLAG_WEAK_REFERENCED 8ULL

struct alignas(16) DarwinObjCPrefix {
    uint32_t    magic;
    int32_t     refcount;
    uint32_t    alloc_size;
    int32_t     tag;
    CGRect64    frame;
    void       *delegate;
    void       *window;
    void       *root_vc;
    void       *layer;
    void       *target;
    const char *selector_name;
    void       *user_info;
    std::string *cpp_str;
    std::vector<void *> *cpp_array;
    std::unordered_map<std::string, void *> *cpp_dict;
    int64_t     num_i64;
    double      num_f64;
    void      (*custom_dealloc)(void *obj);
    uint64_t    obj_flags;
};

static_assert(sizeof(DarwinObjCPrefix) % 16 == 0, "DarwinObjCPrefix must be 16-byte aligned");

#include "apple_classes.inc"

/* ---- Data the game links to ---- */

extern "C" {

DarwinObjCClass ___CFConstantStringClassReference;
DarwinObjCClass __NSConcreteGlobalBlock;
DarwinObjCClass __NSConcreteStackBlock;
DarwinObjCClass __NSConcreteMallocBlock;
uint64_t __objc_empty_cache[2] = {0, 0};
uint64_t __dispatch_main_q[8]  = {1, 0, 0, 0, 0, 0, 0, 0};
uint8_t  _in6addr_any[16]      = {0};
uint8_t  _in6addr_loopback[16] = {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1};

/* Darwin _RuneLocale (4,224 bytes): __runetype[256] at +0x3c, __maplower at +0x43c, __mapupper at +0x83c */
struct DarwinRuneLocale {
    char     __magic[8];
    char     __encoding[32];
    void    *__sgetrune;
    void    *__sputrune;
    int32_t  __invalid_rune;
    uint32_t __runetype[256];
    int32_t  __maplower[256];
    int32_t  __mapupper[256];
    uint8_t  __extra[1088];
};
static_assert(offsetof(DarwinRuneLocale, __runetype) == 0x3c, "__runetype must be at +0x3c");
static_assert(offsetof(DarwinRuneLocale, __maplower) == 0x43c, "__maplower must be at +0x43c");
static_assert(offsetof(DarwinRuneLocale, __mapupper) == 0x83c, "__mapupper must be at +0x83c");
DarwinRuneLocale __DefaultRuneLocale;

uint64_t ___stack_chk_guard                = 0x595e9fbd94fda766ULL;
FILE    *___stdinp                         = NULL;
FILE    *___stdoutp                        = NULL;
FILE    *___stderrp                        = NULL;
void    *___NSDictionary0__                = NULL;
void    *kCFAllocatorNull                  = (void *)0x1;

#define DEFINE_EXT_OBJC_CLASS(cls, sup) \
    DarwinClassRO   _OBJC_RO_META_$_##cls; \
    DarwinClassRO   _OBJC_RO_CLASS_$_##cls; \
    DarwinObjCClass _OBJC_METACLASS_$_##cls; \
    DarwinObjCClass _OBJC_CLASS_$_##cls;

OH2_FOR_EACH_EXT_OBJC_CLASS(DEFINE_EXT_OBJC_CLASS)
#undef DEFINE_EXT_OBJC_CLASS

static DarwinClassRO g_cfconst_str_meta_ro;
static DarwinClassRO g_cfconst_str_cls_ro;
static DarwinObjCClass g_cfconst_str_meta;

static DarwinClassRO g_global_block_ro;
static DarwinClassRO g_stack_block_ro;
static DarwinClassRO g_malloc_block_ro;

} /* extern "C" */

/* ---- Classes, methods and selectors ---- */

namespace {

static std::mutex g_objc_mutex;
static std::unordered_set<std::string> g_sel_pool;
static std::unordered_map<std::string, DarwinObjCClass *> g_class_by_name;
static std::unordered_map<const DarwinObjCClass *, std::unordered_map<const char *, void *>> g_method_table;
static std::unordered_map<const DarwinObjCClass *, std::unordered_map<std::string, void *>> g_method_table_str;
static std::unordered_set<uint64_t> g_logged_missing_sels;

struct alignas(32) ObjcFastCacheEntry {
    const DarwinObjCClass *cls;
    const char            *sel;
    void                  *imp;
    uint64_t               epoch;
};
static constexpr size_t kObjcFastCacheSize = 16384; /* 512 KiB, mask = 0x3fff */

} // namespace

extern "C" {
alignas(64) __attribute__((visibility("hidden"))) ObjcFastCacheEntry g_objc_fast_cache[kObjcFastCacheSize] = {};
__attribute__((visibility("hidden"))) uint64_t g_objc_fast_cache_epoch = 1;
}

namespace {

static const char *intern_selector(const char *name) {
    if (!name) return "";
    auto it = g_sel_pool.insert(name).first;
    return it->c_str();
}

static void register_method_locked(DarwinObjCClass *cls, const char *sel_name, void *imp) {
    if (!cls || !sel_name || !imp) return;
    const char *isel = intern_selector(sel_name);
    g_method_table[cls][isel] = imp;
    g_method_table_str[cls][sel_name] = imp;
    __atomic_add_fetch(&g_objc_fast_cache_epoch, 1ULL, __ATOMIC_RELEASE);
}

static void register_instance_method(DarwinObjCClass *cls, const char *sel_name, void *imp) {
    std::lock_guard<std::mutex> lk(g_objc_mutex);
    register_method_locked(cls, sel_name, imp);
}

static void register_class_method(DarwinObjCClass *cls, const char *sel_name, void *imp) {
    std::lock_guard<std::mutex> lk(g_objc_mutex);
    if (cls && cls->isa) {
        register_method_locked(cls->isa, sel_name, imp);
    }
}

static const char *class_get_name_raw(const DarwinObjCClass *cls) {
    if (!cls) return "nil";
    const DarwinClassRO *ro = (const DarwinClassRO *)(uintptr_t)(cls->data_ptr & ~0x7ULL);
    if (ro && ro->name) return ro->name;
    return "UnknownClass";
}

static uint32_t class_get_instance_size_raw(const DarwinObjCClass *cls) {
    if (!cls) return 64;
    const DarwinClassRO *ro = (const DarwinClassRO *)(uintptr_t)(cls->data_ptr & ~0x7ULL);
    if (ro && ro->instanceSize > 0) return ro->instanceSize;
    return 64;
}

static bool is_valid_class_ptr(const void *p) {
    uintptr_t v = (uintptr_t)p;
    if (v < 0x10000ULL || (v & 0x7ULL) != 0) return false;
    return true;
}

static std::atomic<uintptr_t> g_cached_macho_base{0};
static std::atomic<uintptr_t> g_cached_macho_end{0};

static inline bool is_block_fast(const void *obj) {
    const void *isa = *(void * const *)obj;
    return (isa == (const void *)&__NSConcreteStackBlock ||
            isa == (const void *)&__NSConcreteMallocBlock ||
            isa == (const void *)&__NSConcreteGlobalBlock);
}

static DarwinObjCPrefix *get_heap_prefix(const void *obj) {
    if (!obj) return nullptr;
    uintptr_t v = (uintptr_t)obj;
    if (v < 0x10000ULL || (v & 0x7ULL) != 0) return nullptr;
    if (__builtin_expect(is_block_fast(obj), 0)) return nullptr;
    uintptr_t mbase = g_cached_macho_base.load(std::memory_order_relaxed);
    uintptr_t mend  = g_cached_macho_end.load(std::memory_order_relaxed);
    if (__builtin_expect(mbase == 0, 0)) {
        const MachOImage *img = macho_get_active_image();
        if (img && img->base_addr) {
            mbase = (uintptr_t)img->base_addr;
            mend  = mbase + img->mapped_span;
            g_cached_macho_base.store(mbase, std::memory_order_relaxed);
            g_cached_macho_end.store(mend, std::memory_order_relaxed);
        }
    }
    if (__builtin_expect(v >= mbase && v < mend, 0)) {
        return nullptr; /* Inside static Mach-O segments */
    }
    /* Check if obj is one of our static external class/metaclass/cfstring globals */
    DarwinObjCPrefix *pfx = ((DarwinObjCPrefix *)const_cast<void *>(obj)) - 1;
    if (__builtin_expect(pfx->magic == OH2_OBJC_HEAP_MAGIC, 1)) {
        return pfx;
    }
    return nullptr;
}

static void *alloc_objc_instance(DarwinObjCClass *cls, size_t extra_bytes = 0) {
    if (!cls) cls = &_OBJC_CLASS_$_NSObject;
    uint32_t inst_sz = class_get_instance_size_raw(cls);
    size_t payload_sz = std::max<size_t>(inst_sz + extra_bytes + 64, 512);
    payload_sz = (payload_sz + 15) & ~15ULL;
    size_t total_sz = sizeof(DarwinObjCPrefix) + payload_sz;

    uint8_t *raw = (uint8_t *)calloc(1, total_sz);
    if (!raw) return nullptr;

    DarwinObjCPrefix *pfx = (DarwinObjCPrefix *)raw;
    pfx->magic      = OH2_OBJC_HEAP_MAGIC;
    pfx->refcount   = 1;
    pfx->alloc_size = (uint32_t)payload_sz;

    void *obj = (void *)(raw + sizeof(DarwinObjCPrefix));
    *(DarwinObjCClass **)obj = cls;
    return obj;
}

static void *(*g_autorelease_hook)(void *obj) = nullptr;

static DarwinCFString *create_darwin_cfstring(const char *utf8, size_t len) {
    DarwinCFString *s = (DarwinCFString *)alloc_objc_instance(&_OBJC_CLASS_$_NSString, len + 32);
    if (!s) return nullptr;
    DarwinObjCPrefix *pfx = get_heap_prefix(s);
    pfx->cpp_str = new std::string(utf8 ? utf8 : "", len);
    pfx->obj_flags |= OH2_OBJC_FLAG_RECLAIMABLE;
    s->isa         = &_OBJC_CLASS_$_NSString;
    s->flags       = 0x07c8U;
    s->dynamic_tag = 0x4F483253U; /* 'OH2S' */
    s->cstr        = pfx->cpp_str->c_str();
    s->length      = pfx->cpp_str->size();
    return s;
}

static DarwinCFString *create_darwin_cfstring_cstr(const char *utf8) {
    const char *safe = utf8 ? utf8 : "";
    return create_darwin_cfstring(safe, strlen(safe));
}

static void sync_mutable_cfstring(DarwinCFString *s) {
    DarwinObjCPrefix *pfx = get_heap_prefix(s);
    if (s && pfx && pfx->cpp_str) {
        s->cstr   = pfx->cpp_str->c_str();
        s->length = pfx->cpp_str->size();
    }
}

/* Messages nobody implements behave like messages to nil: every integer and
   floating-point return register reads as zero. */
__attribute__((naked)) static void darwin_objc_fallback_imp(void) {
    __asm__("mov x0, #0\n mov x1, #0\n"
            "movi v0.2d, #0\n movi v1.2d, #0\n movi v2.2d, #0\n movi v3.2d, #0\n"
            "ret");
}

} // namespace

static bool (*g_describe_hook)(const void *obj, char *out, size_t size) = nullptr;
extern "C" void oh2_set_describe_hook(bool (*hook)(const void *obj, char *out, size_t size)) { g_describe_hook = hook; }

extern "C" const char *darwin_cfstring_utf8(const void *cfstr_obj, char *scratch, size_t scratch_size) {
    if (!cfstr_obj || (uintptr_t)cfstr_obj < 0x10000ULL || ((uintptr_t)cfstr_obj & 0x7ULL) != 0) {
        return "(null)";
    }
    const DarwinObjCPrefix *pfx = get_heap_prefix(cfstr_obj);
    if (pfx && pfx->cpp_str) {
        return pfx->cpp_str->c_str();
    }
    const DarwinCFString *cfs = (const DarwinCFString *)cfstr_obj;
    /* Check if this is a static __DATA,__cfstring */
    if (cfs->isa == &___CFConstantStringClassReference ||
        cfs->isa == &_OBJC_CLASS_$_NSString ||
        cfs->isa == &_OBJC_CLASS_$_NSMutableString ||
        (cfs->flags & 0x07c0U) == 0x07c0U) {
        if ((cfs->flags & 0x10U) != 0 && cfs->cstr && scratch && scratch_size > 0) {
            /* UTF-16 __ustring constant */
            const uint16_t *u16 = (const uint16_t *)cfs->cstr;
            size_t n = (size_t)cfs->length;
            size_t out_i = 0;
            for (size_t i = 0; i < n && out_i + 4 < scratch_size; ++i) {
                uint32_t ch = u16[i];
                if (ch >= 0xD800 && ch < 0xDC00 && i + 1 < n) ch = 0x10000 + ((ch - 0xD800) << 10) + (u16[++i] - 0xDC00);
                if (ch < 0x80) {
                    scratch[out_i++] = (char)ch;
                } else {
                    int extra = ch < 0x800 ? 1 : ch < 0x10000 ? 2 : 3;
                    scratch[out_i++] = (char)((0xFF00 >> (extra + 1)) | (ch >> (6 * extra)));
                    while (extra-- > 0) scratch[out_i++] = (char)(0x80 | ((ch >> (6 * extra)) & 0x3F));
                }
            }
            scratch[out_i] = '\0';
            return scratch;
        }
        if (cfs->cstr) return cfs->cstr;
    }
    if (scratch && scratch_size > 0) {
        if (pfx && g_describe_hook && g_describe_hook(cfstr_obj, scratch, scratch_size)) return scratch;
        const DarwinObjCClass *cls = *(const DarwinObjCClass *const *)cfstr_obj;
        snprintf(scratch, scratch_size, "<%s:%p>",
                 is_valid_class_ptr(cls) ? class_get_name_raw(cls) : "Object",
                 cfstr_obj);
        return scratch;
    }
    return "<Object>";
}

static inline void store_objc_fast_cache(const DarwinObjCClass *cls, const char *sel, void *imp, uint64_t ep, size_t hidx) {
    std::lock_guard<std::mutex> lk(g_objc_mutex);
    if (__atomic_load_n(&g_objc_fast_cache_epoch, __ATOMIC_ACQUIRE) != ep) return;
    size_t candidates[2] = { hidx, hidx ^ 1u };
    for (size_t idx : candidates) {
        ObjcFastCacheEntry &ce = g_objc_fast_cache[idx];
        if (__atomic_load_n(&ce.imp, __ATOMIC_RELAXED) == nullptr) {
            ce.cls = cls;
            ce.sel = sel;
            ce.epoch = ep;
            __atomic_store_n(&ce.imp, imp, __ATOMIC_RELEASE);
            return;
        }
    }
}

static void *lookup_imp_from_class(const DarwinObjCClass *start_cls, const char *sel) {
    if (!start_cls || !sel) return (void *)&darwin_objc_fallback_imp;

    const uint64_t ep = __atomic_load_n(&g_objc_fast_cache_epoch, __ATOMIC_ACQUIRE);
    const size_t hidx = ((((uintptr_t)start_cls >> 4) ^ ((uintptr_t)sel >> 2) ^ ((uintptr_t)sel >> 11)) & (kObjcFastCacheSize - 1));
    for (size_t probe = 0; probe < 2; ++probe) {
        const ObjcFastCacheEntry &ce = g_objc_fast_cache[hidx ^ probe];
        void *cimp = __atomic_load_n(&ce.imp, __ATOMIC_ACQUIRE);
        if (__builtin_expect(cimp != nullptr && ce.cls == start_cls && ce.sel == sel && ce.epoch == ep, 1)) {
            return cimp;
        }
    }

    const DarwinObjCClass *cur = start_cls;
    int depth = 0;
    while (cur && is_valid_class_ptr(cur) && depth++ < 32) {
        auto it_cls = g_method_table.find(cur);
        if (it_cls != g_method_table.end()) {
            auto it_m = it_cls->second.find(sel);
            if (it_m != it_cls->second.end()) {
                store_objc_fast_cache(start_cls, sel, it_m->second, ep, hidx);
                return it_m->second;
            }
        }
        auto it_str_cls = g_method_table_str.find(cur);
        if (it_str_cls != g_method_table_str.end()) {
            auto it_sm = it_str_cls->second.find(sel);
            if (it_sm != it_str_cls->second.end()) {
                store_objc_fast_cache(start_cls, sel, it_sm->second, ep, hidx);
                return it_sm->second;
            }
        }
        cur = cur->superclass;
    }

    uint64_t key = ((uint64_t)(uintptr_t)start_cls << 32) ^ (uint64_t)(uintptr_t)sel;
    bool should_log = false;
    {
        std::lock_guard<std::mutex> lk(g_objc_mutex);
        if (g_logged_missing_sels.size() < 256 && g_logged_missing_sels.insert(key).second) {
            should_log = true;
        }
    }
    if (should_log) {
        const DarwinClassRO *ro = (const DarwinClassRO *)(uintptr_t)(start_cls->data_ptr & ~0x7ULL);
        bool is_meta = (ro && (ro->flags & 1U));
        oh2_log_info("[ObjC] Unimplemented selector %c[%s %s] -> returning 0",
                     is_meta ? '+' : '-',
                     class_get_name_raw(start_cls),
                     sel);
    }
    void *fb = (void *)&darwin_objc_fallback_imp;
    store_objc_fast_cache(start_cls, sel, fb, ep, hidx);
    return fb;
}

extern "C" void *darwin_objc_lookup_imp(void *self, const char *sel) {
    if (!self || !sel) return (void *)&darwin_objc_fallback_imp;
    uintptr_t raw_isa = *(uintptr_t *)self;
    if ((raw_isa & 1ULL) != 0) {
        raw_isa &= 0x0000000ffffffff8ULL;
    }
    const DarwinObjCClass *cls = (const DarwinObjCClass *)raw_isa;
    if (!is_valid_class_ptr(cls)) {
        return (void *)&darwin_objc_fallback_imp;
    }
    return lookup_imp_from_class(cls, sel);
}

extern "C" void *darwin_objc_lookup_super2_imp(void *sup_raw, const char *sel) {
    DarwinObjCSuper *sup = (DarwinObjCSuper *)sup_raw;
    if (!sup || !sup->receiver || !sup->current_class || !sel) {
        return (void *)&darwin_objc_fallback_imp;
    }
    const DarwinObjCClass *target_cls = sup->current_class->superclass;
    if (!target_cls) target_cls = sup->current_class;
    return lookup_imp_from_class(target_cls, sel);
}

/* ---- C library ---- */

namespace {

/* Darwin ARM64 144-byte struct stat */
struct DarwinStat64 {
    int32_t         st_dev;
    uint16_t        st_mode;
    uint16_t        st_nlink;
    uint64_t        st_ino;
    uint32_t        st_uid;
    uint32_t        st_gid;
    int32_t         st_rdev;
    int32_t         __pad0;
    struct timespec st_atimespec;
    struct timespec st_mtimespec;
    struct timespec st_ctimespec;
    struct timespec st_birthtimespec;
    int64_t         st_size;
    int64_t         st_blocks;
    int32_t         st_blksize;
    uint32_t        st_flags;
    uint32_t        st_gen;
    int32_t         st_lspare;
    int64_t         st_qspare[2];
};
static_assert(sizeof(DarwinStat64) == 144, "DarwinStat64 must be 144 bytes");

static void darwin_bzero(void *s, size_t n) {
    memset(s, 0, n);
}

static void darwin_memset_pattern16(void *b, const void *pattern16, size_t len) {
    uint8_t *dst = (uint8_t *)b;
    for (size_t i = 0; i < len; ++i) {
        dst[i] = ((const uint8_t *)pattern16)[i & 15];
    }
}

struct DoublePair { double s; double c; };
struct FloatPair  { float s; float c; };

static FloatPair darwin_sincosf_stret(float x) {
    return {sinf(x), cosf(x)};
}

static void darwin_assert_rtn(const char *func, const char *file, int line, const char *expr) {
    oh2_log_error("Darwin __assert_rtn(%s, %s:%d): %s",
                  func ? func : "?", file ? file : "?", line, expr ? expr : "?");
    abort();
}

static void darwin_stack_chk_fail(void) {
    oh2_log_error("Darwin __stack_chk_fail triggered");
    abort();
}

static uint64_t get_arm64_cntfrq(void) {
#if defined(__aarch64__)
    static uint64_t s_freq = []() -> uint64_t {
        uint64_t f = 0;
        asm volatile("mrs %0, cntfrq_el0" : "=r"(f));
        return f;
    }();
    return s_freq;
#else
    return 0;
#endif
}

static uint64_t darwin_mach_absolute_time(void) {
#if defined(__aarch64__)
    if (__builtin_expect(get_arm64_cntfrq() != 0, 1)) {
        uint64_t cnt = 0;
        asm volatile("mrs %0, cntvct_el0" : "=r"(cnt));
        return cnt;
    }
#endif
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

struct DarwinMachTimebaseInfo {
    uint32_t numer;
    uint32_t denom;
};

static double darwin_CACurrentMediaTime(void) {
    uint64_t freq = get_arm64_cntfrq();
    if (freq > 0) {
        return (double)darwin_mach_absolute_time() / (double)freq;
    }
    return (double)darwin_mach_absolute_time() * 1e-9;
}

/* Blocks & Grand Central Dispatch M1 implementation */
struct DarwinBlockLiteral {
    void    *isa;
    int32_t  flags;
    int32_t  reserved;
    void   (*invoke)(void *, ...);
    struct {
        uintptr_t reserved;
        uintptr_t size;
    } *descriptor;
};

struct DarwinDispatchSema {
    pthread_mutex_t mtx;
    pthread_cond_t  cv;
    long            count;
};

static bool darwin_availability_version_check(uint32_t count, const void *versions) {
    (void)count;
    (void)versions;
    return true;
}

static void *darwin_dlsym(void *handle, const char *symbol) {
    if (!symbol) return nullptr;
    /* Darwin RTLD_DEFAULT is (void*)-2, RTLD_NEXT is (void*)-1 */
    std::string underscored = std::string("_") + symbol;
    void *res = darwin_resolve_symbol(nullptr, underscored.c_str());
    if (!res) res = darwin_resolve_symbol(nullptr, symbol);
    if (!res && handle != (void *)(intptr_t)-2 && handle != (void *)(intptr_t)-1 && handle != (void *)0x1) {
        res = dlsym(handle, symbol);
    }
    if (!res) {
        res = dlsym(RTLD_DEFAULT, symbol);
    }
    return res;
}

} // namespace

/* ---- CoreFoundation and the Objective-C runtime ---- */

namespace {

static void darwin_CFRelease(const void *cf) {
    oh2_objc_release_object(const_cast<void *>(cf));
}

static uint64_t darwin_CFGetTypeID(const void *cf) {
    (void)cf;
    return 7ULL; /* CFString type ID */
}

static uint64_t darwin_CFStringGetTypeID(void) {
    return 7ULL;
}

static void *darwin_CFStringCreateWithCStringNoCopy(void *alloc,
                                                    const char *cStr,
                                                    uint32_t encoding,
                                                    void *contentsDeallocator) {
    (void)alloc;
    (void)encoding;
    (void)contentsDeallocator;
    return create_darwin_cfstring_cstr(cStr);
}

static uint8_t darwin_CFStringGetCString(const void *theString,
                                         char *buffer,
                                         int64_t bufferSize,
                                         uint32_t encoding) {
    (void)encoding;
    if (!theString || !buffer || bufferSize <= 0) return 0;
    char scratch[512];
    const char *s = darwin_cfstring_utf8(theString, scratch, sizeof(scratch));
    if (!s) return 0;
    snprintf(buffer, (size_t)bufferSize, "%s", s);
    return 1;
}

static void *darwin_objc_retain(void *obj);
static void darwin_objc_release(void *obj);

static void *darwin_CFArrayCreate(void *allocator, const void **values, int64_t numValues, const void *callBacks) {
    (void)allocator;
    (void)callBacks;
    void *arr = alloc_objc_instance(&_OBJC_CLASS_$_NSMutableArray);
    DarwinObjCPrefix *pfx = get_heap_prefix(arr);
    pfx->cpp_array = new std::vector<void *>();
    for (int64_t i = 0; i < numValues && values; ++i) {
        void *item = const_cast<void *>(values[i]);
        if (item) darwin_objc_retain(item);
        pfx->cpp_array->push_back(item);
    }
    return arr;
}

static int64_t darwin_CFArrayGetCount(const void *theArray) {
    const DarwinObjCPrefix *pfx = get_heap_prefix(theArray);
    if (pfx && pfx->cpp_array) return (int64_t)pfx->cpp_array->size();
    return 0;
}

static const void *darwin_CFArrayGetValueAtIndex(const void *theArray, int64_t idx) {
    const DarwinObjCPrefix *pfx = get_heap_prefix(theArray);
    if (pfx && pfx->cpp_array && idx >= 0 && (size_t)idx < pfx->cpp_array->size()) {
        return (*pfx->cpp_array)[(size_t)idx];
    }
    return nullptr;
}

static void *darwin_CFDataCreateWithBytesNoCopy(void *allocator, const uint8_t *bytes, int64_t length, void *bytesDeallocator) {
    (void)allocator;
    (void)bytesDeallocator;
    void *d = alloc_objc_instance(&_OBJC_CLASS_$_NSData);
    DarwinObjCPrefix *pfx = get_heap_prefix(d);
    if (bytes && length > 0) {
        pfx->cpp_str = new std::string((const char *)bytes, (size_t)length);
    } else {
        pfx->cpp_str = new std::string();
    }
    pfx->obj_flags |= OH2_OBJC_FLAG_RECLAIMABLE;
    return d;
}

static const uint8_t *darwin_CFDataGetBytePtr(const void *theData) {
    const DarwinObjCPrefix *pfx = get_heap_prefix(theData);
    if (pfx && pfx->cpp_str) return (const uint8_t *)pfx->cpp_str->data();
    return nullptr;
}

static int64_t darwin_CFDataGetLength(const void *theData) {
    const DarwinObjCPrefix *pfx = get_heap_prefix(theData);
    if (pfx && pfx->cpp_str) return (int64_t)pfx->cpp_str->size();
    return 0;
}

static const void *darwin_CFDictionaryGetValue(const void *theDict, const void *key) {
    const DarwinObjCPrefix *pfx = get_heap_prefix(theDict);
    if (!pfx || !pfx->cpp_dict || !key) return nullptr;
    char scratch[256];
    const char *k = darwin_cfstring_utf8(key, scratch, sizeof(scratch));
    if (!k) return nullptr;
    auto it = pfx->cpp_dict->find(k);
    return (it != pfx->cpp_dict->end()) ? it->second : nullptr;
}

static void *darwin_CFPropertyListCreateWithData(void *alloc, const void *data, uint64_t opts, uint64_t *fmt, void **err) {
    (void)alloc; (void)data; (void)opts; (void)fmt;
    if (err) *err = nullptr;
    void *dict = alloc_objc_instance(&_OBJC_CLASS_$_NSMutableDictionary);
    DarwinObjCPrefix *pfx = get_heap_prefix(dict);
    pfx->cpp_dict = new std::unordered_map<std::string, void *>();
    (*pfx->cpp_dict)["ProductVersion"] = create_darwin_cfstring_cstr("13.4");
    return dict;
}

struct DarwinCFUUIDBytes {
    uint8_t bytes[16];
};

static void *darwin_objc_alloc(DarwinObjCClass *cls) {
    return alloc_objc_instance(cls);
}

static void *darwin_objc_retain(void *obj) {
    if (!obj) return nullptr;
    uintptr_t v = (uintptr_t)obj;
    if (v >= 0x10000ULL && (v & 0x7ULL) == 0 && __builtin_expect(is_block_fast(obj), 0)) {
        typedef void *(*bcopy_t)(const void *);
        static bcopy_t fn = (bcopy_t)darwin_resolve_symbol(nullptr, "__Block_copy");
        return fn ? fn(obj) : obj;
    }
    DarwinObjCPrefix *pfx = get_heap_prefix(obj);
    if (pfx && !(pfx->obj_flags & OH2_OBJC_FLAG_IMMORTAL)) {
        __atomic_add_fetch(&pfx->refcount, 1, __ATOMIC_RELAXED);
    }
    return obj;
}

static void darwin_objc_release(void *obj) {
    oh2_objc_release_object(obj);
}

static void *darwin_objc_autorelease(void *obj) {
    return g_autorelease_hook ? g_autorelease_hook(obj) : obj;
}

static void darwin_objc_enumerationMutation(void *obj) {
    (void)obj;
}

static void *copy_for_property(void *v) {
    if (!v) return nullptr;
    const char *sel = oh2_objc_intern_selector("copy");
    typedef void *(*fn_t)(void *, const char *);
    return ((fn_t)darwin_objc_lookup_imp(v, sel))(v, sel);
}

static void swap_strong_slot(void *self, void *owned, ptrdiff_t offset) {
    void **slot = (void **)((uint8_t *)self + offset);
    void *old = __atomic_exchange_n(slot, owned, __ATOMIC_ACQ_REL);
    if (old) darwin_objc_release(old);
}

static void darwin_objc_setProperty_atomic(void *self, const char *sel, void *newValue, ptrdiff_t offset) {
    (void)sel;
    if (self) swap_strong_slot(self, darwin_objc_retain(newValue), offset);
}

static void darwin_objc_setProperty_atomic_copy(void *self, const char *sel, void *newValue, ptrdiff_t offset) {
    (void)sel;
    if (self) swap_strong_slot(self, copy_for_property(newValue), offset);
}

static void darwin_objc_setProperty_nonatomic(void *self, const char *sel, void *newValue, ptrdiff_t offset) {
    darwin_objc_setProperty_atomic(self, sel, newValue, offset);
}

static void darwin_objc_setProperty_nonatomic_copy(void *self, const char *sel, void *newValue, ptrdiff_t offset) {
    darwin_objc_setProperty_atomic_copy(self, sel, newValue, offset);
}

} // namespace

/* ---- Basic Foundation and UIKit classes ---- */

namespace {

static void *g_main_bundle        = nullptr;
static void *g_notif_center       = nullptr;
static void *g_file_manager       = nullptr;
/* NSObject core methods */
static void *imp_nsobject_alloc(DarwinObjCClass *cls, const char *sel) {
    (void)sel;
    if (!cls) return nullptr;
    /* Darwin +alloc dispatches [cls allocWithZone:nil], which lets a subclass
       override allocWithZone: (e.g. Director's singleton) before init runs. */
    const char *awz = intern_selector("allocWithZone:");
    void *imp = darwin_objc_lookup_imp(cls, awz);
    if (imp && imp != (void *)&darwin_objc_fallback_imp) {
        typedef void *(*fn_t)(void *, const char *, void *);
        return ((fn_t)imp)(cls, awz, nullptr);
    }
    return alloc_objc_instance(cls);
}
static void *imp_nsobject_allocWithZone(DarwinObjCClass *cls, const char *sel, void *zone) {
    (void)sel; (void)zone;
    return alloc_objc_instance(cls);
}
static void *imp_nsobject_init(void *self, const char *sel) {
    (void)sel;
    return self;
}
static void *imp_nsobject_self(void *self, const char *sel) { (void)sel; return self; }
static void *imp_nsobject_retain(void *self, const char *sel) { (void)sel; return darwin_objc_retain(self); }
static void  imp_nsobject_release(void *self, const char *sel) { (void)sel; oh2_objc_release_object(self); }
static void *imp_nsobject_autorelease(void *self, const char *sel) { (void)sel; return g_autorelease_hook ? g_autorelease_hook(self) : self; }
static void  imp_nsobject_dealloc(void *self, const char *sel) { (void)self; (void)sel; }
/* -copy hands back an owned (+1) reference; immutable objects may share storage. */
static void *imp_nsobject_copy(void *self, const char *sel) { (void)sel; return darwin_objc_retain(self); }
static void *imp_nsobject_class_inst(void *self, const char *sel) {
    (void)sel;
    return self ? *(DarwinObjCClass **)self : nullptr;
}
static void *imp_nsobject_class_meta(DarwinObjCClass *cls, const char *sel) {
    (void)sel;
    return cls;
}
static void *imp_nsobject_superclass(void *self, const char *sel) {
    (void)sel;
    if (!self) return nullptr;
    DarwinObjCClass *cls = *(DarwinObjCClass **)self;
    return cls ? cls->superclass : nullptr;
}
static uint8_t imp_nsobject_respondsToSelector(void *self, const char *sel, const char *query_sel) {
    (void)sel;
    if (!self || !query_sel) return 0;
    return darwin_objc_lookup_imp(self, oh2_objc_intern_selector(query_sel)) != (void *)&darwin_objc_fallback_imp;
}
static uint8_t imp_nsobject_isKindOfClass(void *self, const char *sel, DarwinObjCClass *target_cls) {
    (void)sel;
    if (!self || !target_cls) return 0;
    const DarwinObjCClass *cur = *(const DarwinObjCClass **)self;
    int depth = 0;
    while (cur && is_valid_class_ptr(cur) && depth++ < 32) {
        if (cur == target_cls) return 1;
        cur = cur->superclass;
    }
    return 0;
}
static void *imp_nsobject_description(void *self, const char *sel) {
    (void)sel;
    char scratch[256];
    const char *s = darwin_cfstring_utf8(self, scratch, sizeof(scratch));
    return create_darwin_cfstring_cstr(s);
}

static const char *imp_nsstring_UTF8String(void *self, const char *sel) {
    (void)sel;
    static thread_local char tl_scratch[512];
    return darwin_cfstring_utf8(self, tl_scratch, sizeof(tl_scratch));
}
static void *imp_nsstring_string(DarwinObjCClass *cls, const char *sel) {
    (void)cls; (void)sel;
    return darwin_objc_autorelease(create_darwin_cfstring("", 0));
}
static void *imp_nsstring_stringWithUTF8String(DarwinObjCClass *cls, const char *sel, const char *cstr) {
    (void)cls; (void)sel;
    return darwin_objc_autorelease(create_darwin_cfstring_cstr(cstr));
}
static void *imp_nsstring_initWithUTF8String(void *self, const char *sel, const char *cstr) {
    (void)sel;
    DarwinCFString *s = (DarwinCFString *)self;
    DarwinObjCPrefix *pfx = get_heap_prefix(s);
    if (pfx) {
        delete pfx->cpp_str;
        pfx->cpp_str = new std::string(cstr ? cstr : "");
        s->flags = 0x07c8U;
        sync_mutable_cfstring(s);
        return s;
    }
    return create_darwin_cfstring_cstr(cstr);
}
static void *imp_nsstring_stringWithCString_enc(DarwinObjCClass *cls, const char *sel, const char *cstr, uint64_t enc) {
    (void)cls; (void)sel; (void)enc;
    return darwin_objc_autorelease(create_darwin_cfstring_cstr(cstr));
}
static void *imp_nsstring_stringWithString(DarwinObjCClass *cls, const char *sel, void *other) {
    (void)cls; (void)sel;
    char scratch[512];
    return darwin_objc_autorelease(create_darwin_cfstring_cstr(darwin_cfstring_utf8(other, scratch, sizeof(scratch))));
}
static void *imp_nsstring_initWithString(void *self, const char *sel, void *other) {
    char scratch[512];
    return imp_nsstring_initWithUTF8String(self, sel, darwin_cfstring_utf8(other, scratch, sizeof(scratch)));
}
static void *imp_nsstring_stringByAppendingString(void *self, const char *sel, void *other) {
    (void)sel;
    char s1[512], s2[512];
    std::string res = darwin_cfstring_utf8(self, s1, sizeof(s1));
    res += darwin_cfstring_utf8(other, s2, sizeof(s2));
    return create_darwin_cfstring(res.data(), res.size());
}
static void *imp_nsstring_stringByAppendingPathComponent(void *self, const char *sel, void *comp) {
    (void)sel;
    char s1[512], s2[512];
    std::string base = darwin_cfstring_utf8(self, s1, sizeof(s1));
    std::string add  = darwin_cfstring_utf8(comp, s2, sizeof(s2));
    if (!base.empty() && base.back() != '/' && (add.empty() || add.front() != '/')) {
        base.push_back('/');
    }
    base += add;
    return create_darwin_cfstring(base.data(), base.size());
}
static void imp_nsmutablestring_setString(void *self, const char *sel, void *other) {
    (void)sel;
    DarwinCFString *s = (DarwinCFString *)self;
    DarwinObjCPrefix *pfx = get_heap_prefix(s);
    if (!pfx) return;
    char scratch[512];
    const char *o = darwin_cfstring_utf8(other, scratch, sizeof(scratch));
    if (!pfx->cpp_str) pfx->cpp_str = new std::string(o ? o : "");
    else *pfx->cpp_str = (o ? o : "");
    s->flags = 0x07c8U;
    sync_mutable_cfstring(s);
}
static float imp_nsstring_floatValue(void *self, const char *sel) {
    (void)sel;
    char scratch[128];
    const char *s = darwin_cfstring_utf8(self, scratch, sizeof(scratch));
    return s ? strtof(s, nullptr) : 0.0f;
}
static double imp_nsstring_doubleValue(void *self, const char *sel) {
    (void)sel;
    char scratch[128];
    const char *s = darwin_cfstring_utf8(self, scratch, sizeof(scratch));
    return s ? strtod(s, nullptr) : 0.0;
}
static int32_t imp_nsstring_intValue(void *self, const char *sel) {
    (void)sel;
    char scratch[128];
    const char *s = darwin_cfstring_utf8(self, scratch, sizeof(scratch));
    return s ? (int32_t)strtol(s, nullptr, 10) : 0;
}
static int16_t imp_nsstring_shortValue(void *self, const char *sel) {
    (void)sel;
    char scratch[128];
    const char *s = darwin_cfstring_utf8(self, scratch, sizeof(scratch));
    return s ? (int16_t)strtol(s, nullptr, 10) : 0;
}
static uint8_t imp_nsstring_boolValue(void *self, const char *sel) {
    (void)sel;
    char scratch[128];
    const char *s = darwin_cfstring_utf8(self, scratch, sizeof(scratch));
    return s ? (strtol(s, nullptr, 10) != 0 ? 1 : 0) : 0;
}
static int8_t imp_nsstring_charValue(void *self, const char *sel) {
    (void)sel;
    char scratch[128];
    const char *s = darwin_cfstring_utf8(self, scratch, sizeof(scratch));
    return s ? (int8_t)strtol(s, nullptr, 10) : 0;
}
} // namespace

extern "C" void *darwin_objc_stringWithFormat_impl(void *self, const char *sel, const void *ns_fmt, char *darwin_sp) {
    (void)self;
    (void)sel;
    char fmt_scratch[512];
    const char *fmt = darwin_cfstring_utf8(ns_fmt, fmt_scratch, sizeof(fmt_scratch));
    char out_buf[2048];
    darwin_vsnprintf_objc(out_buf, sizeof(out_buf), fmt ? fmt : "", darwin_sp);
    return darwin_objc_autorelease(create_darwin_cfstring_cstr(out_buf));
}

extern "C" void darwin_objc_appendFormat_impl(void *self, const char *sel, const void *ns_fmt, char *darwin_sp) {
    char fmt_scratch[512];
    const char *fmt = darwin_cfstring_utf8(ns_fmt, fmt_scratch, sizeof(fmt_scratch));
    char out_buf[2048];
    darwin_vsnprintf_objc(out_buf, sizeof(out_buf), fmt ? fmt : "", darwin_sp);
    DarwinCFString *s = (DarwinCFString *)self;
    DarwinObjCPrefix *pfx = get_heap_prefix(s);
    if (!pfx) return;
    if (!pfx->cpp_str) pfx->cpp_str = new std::string();
    *pfx->cpp_str += out_buf;
    s->flags = 0x07c8U;
    sync_mutable_cfstring(s);
}

namespace {

static std::string g_bundle_root = "/";

/* NSBundle */
static void *imp_nsbundle_mainBundle(DarwinObjCClass *cls, const char *sel) {
    (void)cls; (void)sel;
    if (!g_main_bundle) {
        g_main_bundle = alloc_objc_instance(&_OBJC_CLASS_$_NSBundle);
        oh2_objc_mark_immortal(g_main_bundle);
    }
    return g_main_bundle;
}
static void *imp_nsbundle_bundlePath(void *self, const char *sel) {
    (void)self; (void)sel;
    return create_darwin_cfstring_cstr(g_bundle_root.c_str());
}
static void *imp_nsbundle_resourcePath(void *self, const char *sel) {
    (void)self; (void)sel;
    return create_darwin_cfstring_cstr(g_bundle_root.c_str());
}
struct DarwinOSVersion {
    int64_t major;
    int64_t minor;
    int64_t patch;
};
/* NSNotificationCenter & UNUserNotificationCenter & AVAudioSession & NSFileManager & NSUserDefaults */
static void *imp_nsnotif_defaultCenter(DarwinObjCClass *cls, const char *sel) {
    (void)cls; (void)sel;
    if (!g_notif_center) { g_notif_center = alloc_objc_instance(&_OBJC_CLASS_$_NSNotificationCenter); oh2_objc_mark_immortal(g_notif_center); }
    return g_notif_center;
}
static void *imp_nsfilemanager_defaultManager(DarwinObjCClass *cls, const char *sel) {
    (void)cls; (void)sel;
    if (!g_file_manager) { g_file_manager = alloc_objc_instance(&_OBJC_CLASS_$_NSFileManager); oh2_objc_mark_immortal(g_file_manager); }
    return g_file_manager;
}
/* NSArray / NSMutableArray */
static void *imp_nsarray_array(DarwinObjCClass *cls, const char *sel) {
    (void)sel;
    void *a = alloc_objc_instance(cls);
    DarwinObjCPrefix *pfx = get_heap_prefix(a);
    pfx->cpp_array = new std::vector<void *>();
    return a;
}
static void *imp_nsarray_init(void *self, const char *sel) {
    (void)sel;
    DarwinObjCPrefix *pfx = get_heap_prefix(self);
    if (pfx && !pfx->cpp_array) pfx->cpp_array = new std::vector<void *>();
    return self;
}
static uint64_t imp_nsarray_count(void *self, const char *sel) {
    (void)sel;
    DarwinObjCPrefix *pfx = get_heap_prefix(self);
    return (pfx && pfx->cpp_array) ? (uint64_t)pfx->cpp_array->size() : 0ULL;
}
static void *imp_nsarray_objectAtIndex(void *self, const char *sel, uint64_t idx) {
    (void)sel;
    DarwinObjCPrefix *pfx = get_heap_prefix(self);
    if (pfx && pfx->cpp_array && idx < pfx->cpp_array->size()) return (*pfx->cpp_array)[idx];
    return nullptr;
}
static void imp_nsmutablearray_addObject(void *self, const char *sel, void *obj) {
    (void)sel;
    DarwinObjCPrefix *pfx = get_heap_prefix(self);
    if (pfx && obj) {
        if (!pfx->cpp_array) pfx->cpp_array = new std::vector<void *>();
        darwin_objc_retain(obj);
        pfx->cpp_array->push_back(obj);
    }
}
static void imp_nsmutablearray_removeAllObjects(void *self, const char *sel) {
    (void)sel;
    DarwinObjCPrefix *pfx = get_heap_prefix(self);
    if (pfx && pfx->cpp_array) {
        for (void *item : *pfx->cpp_array) darwin_objc_release(item);
        pfx->cpp_array->clear();
    }
}

/* NSDictionary / NSMutableDictionary */
static void *imp_nsdict_dictionary(DarwinObjCClass *cls, const char *sel) {
    (void)sel;
    void *d = alloc_objc_instance(cls);
    DarwinObjCPrefix *pfx = get_heap_prefix(d);
    pfx->cpp_dict = new std::unordered_map<std::string, void *>();
    return d;
}
static void *imp_nsdict_objectForKey(void *self, const char *sel, void *key) {
    (void)sel;
    return const_cast<void *>(darwin_CFDictionaryGetValue(self, key));
}
static void imp_nsmutabledict_setObjectForKey(void *self, const char *sel, void *obj, void *key) {
    (void)sel;
    DarwinObjCPrefix *pfx = get_heap_prefix(self);
    if (!pfx || !key) return;
    if (!pfx->cpp_dict) pfx->cpp_dict = new std::unordered_map<std::string, void *>();
    char scratch[256];
    const char *k = darwin_cfstring_utf8(key, scratch, sizeof(scratch));
    if (!k) return;
    /* Retain first: the new value may be the one being replaced. */
    if (obj) darwin_objc_retain(obj);
    auto old = pfx->cpp_dict->find(k);
    void *prev = nullptr;
    if (old != pfx->cpp_dict->end()) {
        prev = old->second;
        pfx->cpp_dict->erase(old);
    }
    if (obj) (*pfx->cpp_dict)[k] = obj;
    if (prev) darwin_objc_release(prev);
}

/* Foundation C Functions */
static void *darwin_NSStringFromClass(DarwinObjCClass *cls) {
    return create_darwin_cfstring_cstr(class_get_name_raw(cls));
}

} // namespace

/* ---- Symbol table ---- */

namespace {

static std::unordered_map<std::string, void *> g_symbol_table;

static void init_rune_locale(void) {
    memset(&__DefaultRuneLocale, 0, sizeof(__DefaultRuneLocale));
    memcpy(__DefaultRuneLocale.__magic, "RuneMagi", 8);
    snprintf(__DefaultRuneLocale.__encoding, sizeof(__DefaultRuneLocale.__encoding), "NONE");
    __DefaultRuneLocale.__invalid_rune = -3;

    for (int c = 0; c < 256; ++c) {
        uint32_t f = 0;
        if (c < 128) {
            if (iscntrl(c))  f |= 0x00000200U; /* _CTYPE_C */
            if (isspace(c))  f |= 0x00004000U; /* _CTYPE_S */
            if (isblank(c))  f |= 0x00020000U; /* _CTYPE_B */
            if (isdigit(c))  f |= 0x00000400U | 0x00010000U | 0x00000800U | 0x00040000U; /* D|X|G|R */
            if (isupper(c))  f |= 0x00008000U | 0x00000100U | 0x00000800U | 0x00040000U; /* U|A|G|R */
            if (islower(c))  f |= 0x00001000U | 0x00000100U | 0x00000800U | 0x00040000U; /* L|A|G|R */
            if (isxdigit(c)) f |= 0x00010000U; /* _CTYPE_X */
            if (ispunct(c))  f |= 0x00002000U | 0x00000800U | 0x00040000U; /* P|G|R */
            if (isprint(c))  f |= 0x00040000U; /* _CTYPE_R */
        }
        __DefaultRuneLocale.__runetype[c] = f;
        __DefaultRuneLocale.__maplower[c] = (c >= 'A' && c <= 'Z') ? (c + 32) : c;
        __DefaultRuneLocale.__mapupper[c] = (c >= 'a' && c <= 'z') ? (c - 32) : c;
    }
}

static void init_external_objc_classes(void) {
#define INIT_EXT_CLASS_STRUCT(cls, sup) \
    do { \
        memset(&_OBJC_RO_META_$_##cls, 0, sizeof(DarwinClassRO)); \
        _OBJC_RO_META_$_##cls.flags         = 1U; /* RO_META */ \
        _OBJC_RO_META_$_##cls.instanceStart = 40U; \
        _OBJC_RO_META_$_##cls.instanceSize  = 40U; \
        _OBJC_RO_META_$_##cls.name          = #cls; \
        \
        memset(&_OBJC_RO_CLASS_$_##cls, 0, sizeof(DarwinClassRO)); \
        _OBJC_RO_CLASS_$_##cls.flags         = 0U; \
        _OBJC_RO_CLASS_$_##cls.instanceStart = 8U; \
        _OBJC_RO_CLASS_$_##cls.instanceSize  = 64U; \
        _OBJC_RO_CLASS_$_##cls.name          = #cls; \
        \
        _OBJC_METACLASS_$_##cls.isa                 = &_OBJC_METACLASS_$_NSObject; \
        _OBJC_METACLASS_$_##cls.superclass          = &_OBJC_METACLASS_$_##sup; \
        _OBJC_METACLASS_$_##cls.cache_buckets       = &__objc_empty_cache; \
        _OBJC_METACLASS_$_##cls.cache_mask_occupied = 0; \
        _OBJC_METACLASS_$_##cls.data_ptr            = (uint64_t)(uintptr_t)&_OBJC_RO_META_$_##cls; \
        \
        _OBJC_CLASS_$_##cls.isa                 = &_OBJC_METACLASS_$_##cls; \
        _OBJC_CLASS_$_##cls.superclass          = &_OBJC_CLASS_$_##sup; \
        _OBJC_CLASS_$_##cls.cache_buckets       = &__objc_empty_cache; \
        _OBJC_CLASS_$_##cls.cache_mask_occupied = 0; \
        _OBJC_CLASS_$_##cls.data_ptr            = (uint64_t)(uintptr_t)&_OBJC_RO_CLASS_$_##cls; \
        \
        g_class_by_name[#cls] = &_OBJC_CLASS_$_##cls; \
        g_symbol_table["_OBJC_CLASS_$_" #cls]     = &_OBJC_CLASS_$_##cls; \
        g_symbol_table["_OBJC_METACLASS_$_" #cls] = &_OBJC_METACLASS_$_##cls; \
    } while (0);

#define _OBJC_CLASS_$_NULL     _OBJC_CLASS_$_NSObject
#define _OBJC_METACLASS_$_NULL _OBJC_METACLASS_$_NSObject
    OH2_FOR_EACH_EXT_OBJC_CLASS(INIT_EXT_CLASS_STRUCT)
#undef _OBJC_CLASS_$_NULL
#undef _OBJC_METACLASS_$_NULL
#undef INIT_EXT_CLASS_STRUCT

    /* Fix root NSObject superclass & metaclass.superclass */
    _OBJC_CLASS_$_NSObject.superclass     = nullptr;
    _OBJC_METACLASS_$_NSObject.isa        = &_OBJC_METACLASS_$_NSObject;
    _OBJC_METACLASS_$_NSObject.superclass = &_OBJC_CLASS_$_NSObject;
    _OBJC_RO_META_$_NSObject.flags        = 3U; /* RO_META | RO_ROOT */
    _OBJC_RO_CLASS_$_NSObject.flags       = 2U; /* RO_ROOT */

    /* Configure ___CFConstantStringClassReference as a subclass of NSString */
    memset(&g_cfconst_str_meta_ro, 0, sizeof(DarwinClassRO));
    g_cfconst_str_meta_ro.flags = 1U;
    g_cfconst_str_meta_ro.instanceSize = 40U;
    g_cfconst_str_meta_ro.name = "__NSCFConstantString";
    g_cfconst_str_meta.isa = &_OBJC_METACLASS_$_NSObject;
    g_cfconst_str_meta.superclass = &_OBJC_METACLASS_$_NSString;
    g_cfconst_str_meta.cache_buckets = &__objc_empty_cache;
    g_cfconst_str_meta.data_ptr = (uint64_t)(uintptr_t)&g_cfconst_str_meta_ro;

    memset(&g_cfconst_str_cls_ro, 0, sizeof(DarwinClassRO));
    g_cfconst_str_cls_ro.instanceSize = 32U;
    g_cfconst_str_cls_ro.name = "__NSCFConstantString";
    ___CFConstantStringClassReference.isa = &g_cfconst_str_meta;
    ___CFConstantStringClassReference.superclass = &_OBJC_CLASS_$_NSString;
    ___CFConstantStringClassReference.cache_buckets = &__objc_empty_cache;
    ___CFConstantStringClassReference.data_ptr = (uint64_t)(uintptr_t)&g_cfconst_str_cls_ro;

    /* Configure __NSConcreteGlobalBlock & __NSConcreteStackBlock as subclasses of NSObject */
    memset(&g_global_block_ro, 0, sizeof(DarwinClassRO));
    g_global_block_ro.instanceSize = 32U;
    g_global_block_ro.name = "__NSGlobalBlock__";
    __NSConcreteGlobalBlock.isa = &_OBJC_METACLASS_$_NSObject;
    __NSConcreteGlobalBlock.superclass = &_OBJC_CLASS_$_NSObject;
    __NSConcreteGlobalBlock.cache_buckets = &__objc_empty_cache;
    __NSConcreteGlobalBlock.data_ptr = (uint64_t)(uintptr_t)&g_global_block_ro;

    memset(&g_stack_block_ro, 0, sizeof(DarwinClassRO));
    g_stack_block_ro.instanceSize = 32U;
    g_stack_block_ro.name = "__NSStackBlock__";
    __NSConcreteStackBlock.isa = &_OBJC_METACLASS_$_NSObject;
    __NSConcreteStackBlock.superclass = &_OBJC_CLASS_$_NSObject;
    __NSConcreteStackBlock.cache_buckets = &__objc_empty_cache;
    __NSConcreteStackBlock.data_ptr = (uint64_t)(uintptr_t)&g_stack_block_ro;

    memset(&g_malloc_block_ro, 0, sizeof(DarwinClassRO));
    g_malloc_block_ro.instanceSize = 32U;
    g_malloc_block_ro.name = "__NSMallocBlock__";
    __NSConcreteMallocBlock.isa = &_OBJC_METACLASS_$_NSObject;
    __NSConcreteMallocBlock.superclass = &_OBJC_CLASS_$_NSObject;
    __NSConcreteMallocBlock.cache_buckets = &__objc_empty_cache;
    __NSConcreteMallocBlock.data_ptr = (uint64_t)(uintptr_t)&g_malloc_block_ro;

    /* Register core methods on NSObject */
    register_class_method(&_OBJC_CLASS_$_NSObject, "alloc", (void *)&imp_nsobject_alloc);
    register_class_method(&_OBJC_CLASS_$_NSObject, "allocWithZone:", (void *)&imp_nsobject_allocWithZone);
    register_class_method(&_OBJC_CLASS_$_NSObject, "class", (void *)&imp_nsobject_class_meta);
    register_instance_method(&_OBJC_CLASS_$_NSObject, "init", (void *)&imp_nsobject_init);
    register_instance_method(&_OBJC_CLASS_$_NSObject, "self", (void *)&imp_nsobject_self);
    register_instance_method(&_OBJC_CLASS_$_NSObject, "retain", (void *)&imp_nsobject_retain);
    register_instance_method(&_OBJC_CLASS_$_NSObject, "release", (void *)&imp_nsobject_release);
    register_instance_method(&_OBJC_CLASS_$_NSObject, "autorelease", (void *)&imp_nsobject_autorelease);
    register_instance_method(&_OBJC_CLASS_$_NSObject, "dealloc", (void *)&imp_nsobject_dealloc);
    register_instance_method(&_OBJC_CLASS_$_NSObject, "copy", (void *)&imp_nsobject_copy);
    register_instance_method(&_OBJC_CLASS_$_NSObject, "mutableCopy", (void *)&imp_nsobject_copy);
    register_instance_method(&_OBJC_CLASS_$_NSObject, "class", (void *)&imp_nsobject_class_inst);
    register_instance_method(&_OBJC_CLASS_$_NSObject, "superclass", (void *)&imp_nsobject_superclass);
    register_instance_method(&_OBJC_CLASS_$_NSObject, "respondsToSelector:", (void *)&imp_nsobject_respondsToSelector);
    register_instance_method(&_OBJC_CLASS_$_NSObject, "isKindOfClass:", (void *)&imp_nsobject_isKindOfClass);
    register_instance_method(&_OBJC_CLASS_$_NSObject, "description", (void *)&imp_nsobject_description);

    /* Register NSString & NSMutableString methods */
    register_class_method(&_OBJC_CLASS_$_NSString, "string", (void *)&imp_nsstring_string);
    register_class_method(&_OBJC_CLASS_$_NSString, "stringWithUTF8String:", (void *)&imp_nsstring_stringWithUTF8String);
    register_class_method(&_OBJC_CLASS_$_NSString, "stringWithCString:encoding:", (void *)&imp_nsstring_stringWithCString_enc);
    register_class_method(&_OBJC_CLASS_$_NSString, "stringWithString:", (void *)&imp_nsstring_stringWithString);
    register_class_method(&_OBJC_CLASS_$_NSString, "stringWithFormat:", (void *)&darwin_objc_stringWithFormat);
    register_instance_method(&_OBJC_CLASS_$_NSString, "UTF8String", (void *)&imp_nsstring_UTF8String);
    register_instance_method(&_OBJC_CLASS_$_NSString, "initWithString:", (void *)&imp_nsstring_initWithString);
    register_instance_method(&_OBJC_CLASS_$_NSString, "stringByAppendingString:", (void *)&imp_nsstring_stringByAppendingString);
    register_instance_method(&_OBJC_CLASS_$_NSString, "stringByAppendingPathComponent:", (void *)&imp_nsstring_stringByAppendingPathComponent);
    register_instance_method(&_OBJC_CLASS_$_NSString, "floatValue", (void *)&imp_nsstring_floatValue);
    register_instance_method(&_OBJC_CLASS_$_NSString, "doubleValue", (void *)&imp_nsstring_doubleValue);
    register_instance_method(&_OBJC_CLASS_$_NSString, "intValue", (void *)&imp_nsstring_intValue);
    register_instance_method(&_OBJC_CLASS_$_NSString, "integerValue", (void *)&imp_nsstring_intValue);
    register_instance_method(&_OBJC_CLASS_$_NSString, "shortValue", (void *)&imp_nsstring_shortValue);
    register_instance_method(&_OBJC_CLASS_$_NSString, "boolValue", (void *)&imp_nsstring_boolValue);
    register_instance_method(&_OBJC_CLASS_$_NSString, "charValue", (void *)&imp_nsstring_charValue);
    register_instance_method(&_OBJC_CLASS_$_NSMutableString, "setString:", (void *)&imp_nsmutablestring_setString);
    register_instance_method(&_OBJC_CLASS_$_NSMutableString, "appendFormat:", (void *)&darwin_objc_appendFormat);

    /* Register NSBundle methods */
    register_class_method(&_OBJC_CLASS_$_NSBundle, "mainBundle", (void *)&imp_nsbundle_mainBundle);
    register_instance_method(&_OBJC_CLASS_$_NSBundle, "bundlePath", (void *)&imp_nsbundle_bundlePath);
    register_instance_method(&_OBJC_CLASS_$_NSBundle, "resourcePath", (void *)&imp_nsbundle_resourcePath);

    /* Register NSProcessInfo, NSNotificationCenter, UNUserNotificationCenter, AVAudioSession, NSTimer, NSThread */
    register_class_method(&_OBJC_CLASS_$_NSNotificationCenter, "defaultCenter", (void *)&imp_nsnotif_defaultCenter);
    register_class_method(&_OBJC_CLASS_$_NSFileManager, "defaultManager", (void *)&imp_nsfilemanager_defaultManager);

    /* Register NSArray / NSMutableArray / NSDictionary / NSMutableDictionary */
    register_class_method(&_OBJC_CLASS_$_NSArray, "array", (void *)&imp_nsarray_array);
    register_instance_method(&_OBJC_CLASS_$_NSArray, "init", (void *)&imp_nsarray_init);
    register_instance_method(&_OBJC_CLASS_$_NSArray, "count", (void *)&imp_nsarray_count);
    register_instance_method(&_OBJC_CLASS_$_NSArray, "objectAtIndex:", (void *)&imp_nsarray_objectAtIndex);
    register_instance_method(&_OBJC_CLASS_$_NSMutableArray, "addObject:", (void *)&imp_nsmutablearray_addObject);
    register_instance_method(&_OBJC_CLASS_$_NSMutableArray, "removeAllObjects", (void *)&imp_nsmutablearray_removeAllObjects);

    register_instance_method(&_OBJC_CLASS_$_NSDictionary, "objectForKey:", (void *)&imp_nsdict_objectForKey);
    register_instance_method(&_OBJC_CLASS_$_NSMutableDictionary, "setObject:forKey:", (void *)&imp_nsmutabledict_setObjectForKey);

    ___NSDictionary0__ = imp_nsdict_dictionary(&_OBJC_CLASS_$_NSDictionary, "dictionary");
    oh2_objc_mark_immortal(___NSDictionary0__);
}

} // namespace

extern "C" void oh2_symbol_resolver_init(MachOImage *img) {
    (void)img;
    if (!g_symbol_table.empty()) return;

    ___stdinp  = stdin;
    ___stdoutp = stdout;
    ___stderrp = stderr;

    init_rune_locale();

    init_external_objc_classes();

    g_symbol_table["___CFConstantStringClassReference"] = (void *)&___CFConstantStringClassReference;
    g_symbol_table["__NSConcreteGlobalBlock"]           = (void *)&__NSConcreteGlobalBlock;
    g_symbol_table["__NSConcreteStackBlock"]            = (void *)&__NSConcreteStackBlock;
    g_symbol_table["__objc_empty_cache"]                = (void *)&__objc_empty_cache;
    g_symbol_table["__dispatch_main_q"]                 = (void *)&__dispatch_main_q;
    g_symbol_table["_in6addr_any"]                      = (void *)&_in6addr_any;
    g_symbol_table["_in6addr_loopback"]                 = (void *)&_in6addr_loopback;

    g_symbol_table["___stack_chk_guard"]              = (void *)&___stack_chk_guard;
    g_symbol_table["_kCFAllocatorNull"]               = (void *)&kCFAllocatorNull;

    g_symbol_table["__ZSt9terminatev"]                   = (void *)&std::terminate;
    g_symbol_table["__ZTVN10__cxxabiv117__class_type_infoE"]    = (void *)&_ZTVN10__cxxabiv117__class_type_infoE;
    g_symbol_table["__ZTVN10__cxxabiv120__si_class_type_infoE"] = (void *)&_ZTVN10__cxxabiv120__si_class_type_infoE;
    g_symbol_table["___cxa_begin_catch"]                 = (void *)&__cxxabiv1::__cxa_begin_catch;
    g_symbol_table["___cxa_pure_virtual"]                = (void *)&__cxxabiv1::__cxa_pure_virtual;
    g_symbol_table["___gxx_personality_v0"]              = (void *)&__gxx_personality_v0;

    g_symbol_table["_sscanf"]         = (void *)&darwin_sscanf;
    g_symbol_table["_fcntl"]          = (void *)&darwin_fcntl;

    g_symbol_table["_objc_alloc"]                    = (void *)&darwin_objc_alloc;
    g_symbol_table["_objc_enumerationMutation"]      = (void *)&darwin_objc_enumerationMutation;
    g_symbol_table["_objc_setProperty_nonatomic"]    = (void *)&darwin_objc_setProperty_nonatomic;
    g_symbol_table["_objc_setProperty_nonatomic_copy"]= (void *)&darwin_objc_setProperty_nonatomic_copy;

    g_symbol_table["_CFDataCreateWithBytesNoCopy"]    = (void *)&darwin_CFDataCreateWithBytesNoCopy;
    g_symbol_table["_CFDictionaryGetValue"]           = (void *)&darwin_CFDictionaryGetValue;
    g_symbol_table["_CFRelease"]                      = (void *)&darwin_CFRelease;
    g_symbol_table["_CFStringCreateWithCStringNoCopy"]= (void *)&darwin_CFStringCreateWithCStringNoCopy;
    g_symbol_table["_CFStringGetCString"]             = (void *)&darwin_CFStringGetCString;
    g_symbol_table["_CFGetTypeID"]                    = (void *)&darwin_CFGetTypeID;
    g_symbol_table["_CFStringGetTypeID"]              = (void *)&darwin_CFStringGetTypeID;
    g_symbol_table["_CFPropertyListCreateWithData"]   = (void *)&darwin_CFPropertyListCreateWithData;
    g_symbol_table["_CFPropertyListCreateFromXMLData"]= (void *)&darwin_CFPropertyListCreateWithData;

    g_symbol_table["_NSStringFromClass"]                     = (void *)&darwin_NSStringFromClass;
    g_symbol_table["_CACurrentMediaTime"]                    = (void *)&darwin_CACurrentMediaTime;

    g_symbol_table["__availability_version_check"]     = (void *)&darwin_availability_version_check;
    g_symbol_table["__Unwind_Resume"]                  = (void *)&_Unwind_Resume;
    g_symbol_table["___sincosf_stret"]                 = (void *)&darwin_sincosf_stret;
    g_symbol_table["___assert_rtn"]                    = (void *)&darwin_assert_rtn;
    g_symbol_table["___stack_chk_fail"]                = (void *)&darwin_stack_chk_fail;

    g_symbol_table["_dlsym"]                           = (void *)&darwin_dlsym;

    g_symbol_table["_acosf"]       = (void *)&acosf;
    g_symbol_table["_atan2f"]      = (void *)&atan2f;
    g_symbol_table["_bind"]        = (void *)&bind;
    g_symbol_table["_bzero"]       = (void *)&darwin_bzero;
    g_symbol_table["_calloc"]      = (void *)&calloc;
    g_symbol_table["_close"]       = (void *)&close;
    g_symbol_table["_connect"]     = (void *)&connect;
    g_symbol_table["_cosf"]        = (void *)&cosf;
    g_symbol_table["_exp2"]        = (void *)static_cast<double(*)(double)>(&exp2);
    g_symbol_table["_exp2f"]       = (void *)&exp2f;
    g_symbol_table["_expf"]        = (void *)&expf;
    g_symbol_table["_fclose"]      = (void *)&fclose;
    g_symbol_table["_fopen"]       = (void *)&fopen;
    g_symbol_table["_fread"]       = (void *)&fread;
    g_symbol_table["_free"]        = (void *)&free;
    g_symbol_table["_freeaddrinfo"]= (void *)&freeaddrinfo;
    g_symbol_table["_fseek"]       = (void *)&fseek;
    g_symbol_table["_ftell"]       = (void *)&ftell;
    g_symbol_table["_getaddrinfo"] = (void *)&getaddrinfo;
    g_symbol_table["_getpeername"] = (void *)&getpeername;
    g_symbol_table["_getsockname"] = (void *)&getsockname;
    g_symbol_table["_gettimeofday"]= (void *)&gettimeofday;
    g_symbol_table["_if_nametoindex"]= (void *)&if_nametoindex;
    g_symbol_table["_malloc"]      = (void *)&malloc;
    g_symbol_table["_memcpy"]      = (void *)&memcpy;
    g_symbol_table["_memset_pattern16"] = (void *)&darwin_memset_pattern16;
    g_symbol_table["_pause"]       = (void *)&pause;
    g_symbol_table["_powf"]        = (void *)&powf;
    g_symbol_table["_realloc"]     = (void *)&realloc;
    g_symbol_table["_recvfrom"]    = (void *)&recvfrom;
    g_symbol_table["_rewind"]      = (void *)&rewind;
    g_symbol_table["_sendto"]      = (void *)&sendto;
    g_symbol_table["_setsockopt"]  = (void *)&setsockopt;
    g_symbol_table["_sinf"]        = (void *)&sinf;
    g_symbol_table["_socket"]      = (void *)&socket;
    g_symbol_table["_srand"]       = (void *)&srand;
    g_symbol_table["_strcmp"]      = (void *)&strcmp;
    g_symbol_table["_strerror"]    = (void *)&strerror;
    g_symbol_table["_strlen"]      = (void *)&strlen;
    oh2_log_info("Symbol resolver ready: %zu entries", g_symbol_table.size());
}

extern "C" void *darwin_resolve_symbol(const char *dylib_path, const char *sym_name) {
    (void)dylib_path;
    if (!sym_name) return nullptr;
    auto it = g_symbol_table.find(sym_name);
    if (it != g_symbol_table.end()) {
        return it->second;
    }
    return nullptr;
}

static int32_t read_i32_le(const uint8_t *p) {
    return (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
}

static void register_macho_method_list(DarwinObjCClass *cls, const DarwinMethodList *mlist) {
    if (!cls || !mlist) return;
    uint32_t count = mlist->count;
    if (mlist->entsizeAndFlags & 0x80000000U) {
        /* Relative/small method list: 12-byte entries with signed offsets from each field address. */
        const uint8_t *entries = (const uint8_t *)mlist + 8;
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t *entry = entries + i * 12;
            int32_t nameOff = read_i32_le(entry);
            int32_t impOff = read_i32_le(entry + 8);
            uintptr_t nameField = (uintptr_t)entry;
            uintptr_t impField = (uintptr_t)(entry + 8);
            const char *sel = *(const char **)(nameField + (intptr_t)nameOff);
            void *imp = (void *)(impField + (intptr_t)impOff);
            if (sel && imp) {
                register_method_locked(cls, sel, imp);
            }
        }
        return;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const DarwinMethodEntry &m = mlist->entries[i];
        if (m.name && m.imp) {
            register_method_locked(cls, m.name, m.imp);
        }
    }
}

static bool macho_ptr_is_local(const MachOImage *img, const void *p) {
    if (!img || !p) return false;
    uintptr_t v = (uintptr_t)p;
    if (v < 0x10000ULL) return false;
    for (uint32_t i = 0; i < img->num_segments; ++i) {
        const MachOSegment *seg = &img->segments[i];
        if (!seg->mapped_addr || seg->vmsize == 0) continue;
        uintptr_t start = (uintptr_t)seg->mapped_addr;
        if (v >= start && v < start + seg->vmsize) return true;
    }
    return false;
}

static uint32_t ivar_alignment_from_entry(const uint8_t *entry) {
    uint32_t raw = read_i32_le(entry + 24);
    if (raw == 0xFFFFFFFFU) return 8U;
    if (raw > 31U) return 1U;
    return 1U << raw;
}

static void slide_local_class_ivars(MachOImage *img, DarwinObjCClass *cls) {
    if (!cls || !img) return;
    DarwinObjCClass *supercls = cls->superclass;
    if (!supercls || !macho_ptr_is_local(img, supercls)) return;
    const DarwinClassRO *super_ro = (const DarwinClassRO *)(uintptr_t)(supercls->data_ptr & ~0x7ULL);
    DarwinClassRO *ro = (DarwinClassRO *)(uintptr_t)(cls->data_ptr & ~0x7ULL);
    if (!super_ro || !ro || ro->instanceStart >= super_ro->instanceSize) return;

    uint32_t diff = super_ro->instanceSize - ro->instanceStart;
    uint32_t maxAlignment = 1U;
    const uint8_t *ivars = (const uint8_t *)ro->ivars;
    uint32_t entsize = 0U;
    uint32_t count = 0U;
    if (ivars) {
        entsize = read_i32_le(ivars);
        count = read_i32_le(ivars + 4);
        if (entsize == 0U) entsize = 32U;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t a = ivar_alignment_from_entry(ivars + 8 + i * entsize);
            if (a > maxAlignment) maxAlignment = a;
        }
    }
    uint32_t alignMask = maxAlignment - 1U;
    diff = (diff + alignMask) & ~alignMask;

    if (ivars) {
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t *entry = ivars + 8 + i * entsize;
            uint64_t offptr_raw = *(const uint64_t *)(const void *)entry;
            uint32_t *slot = (uint32_t *)(uintptr_t)offptr_raw;
            if (slot && macho_ptr_is_local(img, slot)) {
                *slot = *slot + diff;
            }
        }
    }
    ro->instanceStart += diff;
    ro->instanceSize += diff;
}

static int local_class_depth(const MachOImage *img, DarwinObjCClass *cls) {
    int depth = 0;
    DarwinObjCClass *cur = cls;
    while (cur && macho_ptr_is_local(img, cur->superclass)) {
        cur = cur->superclass;
        depth++;
        if (depth > 64) break;
    }
    return depth;
}

extern "C" int oh2_objc_register_image(MachOImage *img) {
    if (!img) return -1;
    std::lock_guard<std::mutex> lk(g_objc_mutex);

    /* 1. Intern all selectors in __DATA,__objc_selrefs */
    const MachOSection *sel_sec = macho_find_section(img, "__DATA", "__objc_selrefs");
    if (sel_sec && sel_sec->mapped_addr) {
        const char **sels = (const char **)sel_sec->mapped_addr;
        uint32_t count = (uint32_t)(sel_sec->size / sizeof(void *));
        for (uint32_t i = 0; i < count; ++i) {
            if (sels[i]) {
                sels[i] = intern_selector(sels[i]);
            }
        }
        img->objc_selref_count = count;
    }

    /* 2. Register all local classes in __DATA_CONST or __DATA __objc_classlist */
    const MachOSection *cls_sec = macho_find_section(img, "__DATA_CONST", "__objc_classlist");
    if (!cls_sec) cls_sec = macho_find_section(img, "__DATA", "__objc_classlist");
    if (cls_sec && cls_sec->mapped_addr) {
        DarwinObjCClass **cls_list = (DarwinObjCClass **)cls_sec->mapped_addr;
        uint32_t count = (uint32_t)(cls_sec->size / sizeof(void *));
        std::vector<DarwinObjCClass *> local_classes;
        for (uint32_t i = 0; i < count; ++i) {
            DarwinObjCClass *cls = cls_list[i];
            if (!cls) continue;
            local_classes.push_back(cls);
            const DarwinClassRO *ro = (const DarwinClassRO *)(uintptr_t)(cls->data_ptr & ~0x7ULL);
            if (ro && ro->name) {
                g_class_by_name[ro->name] = cls;
            }
            if (ro && ro->baseMethodList) {
                register_macho_method_list(cls, ro->baseMethodList);
            }
            if (cls->isa && is_valid_class_ptr(cls->isa)) {
                const DarwinClassRO *mro = (const DarwinClassRO *)(uintptr_t)(cls->isa->data_ptr & ~0x7ULL);
                if (mro && mro->baseMethodList) {
                    register_macho_method_list(cls->isa, mro->baseMethodList);
                }
            }
        }
        std::sort(local_classes.begin(), local_classes.end(),
                  [img](DarwinObjCClass *a, DarwinObjCClass *b) {
                      return local_class_depth(img, a) < local_class_depth(img, b);
                  });
        for (DarwinObjCClass *cls : local_classes) {
            slide_local_class_ivars(img, cls);
        }
        img->objc_class_count = count;
    }

    /* 3. Register categories in __DATA_CONST or __DATA __objc_catlist */
    const MachOSection *cat_sec = macho_find_section(img, "__DATA_CONST", "__objc_catlist");
    if (!cat_sec) cat_sec = macho_find_section(img, "__DATA", "__objc_catlist");
    if (cat_sec && cat_sec->mapped_addr) {
        DarwinCategory **cat_list = (DarwinCategory **)cat_sec->mapped_addr;
        uint32_t count = (uint32_t)(cat_sec->size / sizeof(void *));
        for (uint32_t i = 0; i < count; ++i) {
            DarwinCategory *cat = cat_list[i];
            if (!cat || !cat->cls) continue;
            if (cat->instanceMethods) {
                register_macho_method_list(cat->cls, cat->instanceMethods);
            }
            if (cat->classMethods && cat->cls->isa) {
                register_macho_method_list(cat->cls->isa, cat->classMethods);
            }
        }
        img->objc_cat_count = count;
    }

    /* 4. Count protocols in __DATA_CONST or __DATA __objc_protolist and CFStrings in __DATA_CONST or __DATA __cfstring */
    const MachOSection *proto_sec = macho_find_section(img, "__DATA_CONST", "__objc_protolist");
    if (!proto_sec) proto_sec = macho_find_section(img, "__DATA", "__objc_protolist");
    if (proto_sec) {
        img->objc_proto_count = (uint32_t)(proto_sec->size / sizeof(void *));
    }
    const MachOSection *cfs_sec = macho_find_section(img, "__DATA_CONST", "__cfstring");
    if (!cfs_sec) cfs_sec = macho_find_section(img, "__DATA", "__cfstring");
    if (cfs_sec) {
        img->cfstring_count = (uint32_t)(cfs_sec->size / sizeof(DarwinCFString));
    }

    oh2_log_info("ObjC static metadata registered: classes=%u categories=%u protocols=%u selrefs=%u cfstrings=%u",
                 img->objc_class_count,
                 img->objc_cat_count,
                 img->objc_proto_count,
                 img->objc_selref_count,
                 img->cfstring_count);
    return 0;
}

/* ---- API used by the bridges ---- */

extern "C" void oh2_symbol_register_override(const char *sym_name, void *addr) {
    if (!sym_name) return;
    if (g_symbol_table.empty()) {
        oh2_symbol_resolver_init(nullptr);
    }
    g_symbol_table[sym_name] = addr;
}

static DarwinObjCClass *ensure_dynamic_class_locked(const char *cls_name, const char *super_name) {
    if (!cls_name || !cls_name[0]) return &_OBJC_CLASS_$_NSObject;
    auto it = g_class_by_name.find(cls_name);
    if (it != g_class_by_name.end()) return it->second;

    DarwinObjCClass *super_cls = &_OBJC_CLASS_$_NSObject;
    if (super_name && super_name[0]) {
        auto sit = g_class_by_name.find(super_name);
        if (sit != g_class_by_name.end()) super_cls = sit->second;
    }

    const char *interned_name = intern_selector(cls_name);
    DarwinClassRO   *ro_meta  = (DarwinClassRO *)calloc(1, sizeof(DarwinClassRO));
    DarwinClassRO   *ro_cls   = (DarwinClassRO *)calloc(1, sizeof(DarwinClassRO));
    DarwinObjCClass *meta     = (DarwinObjCClass *)calloc(1, sizeof(DarwinObjCClass));
    DarwinObjCClass *cls      = (DarwinObjCClass *)calloc(1, sizeof(DarwinObjCClass));

    ro_meta->flags        = 1U;
    ro_meta->instanceSize = sizeof(DarwinObjCClass);
    ro_meta->name         = interned_name;

    ro_cls->flags         = 0U;
    ro_cls->instanceStart = 8U;
    ro_cls->instanceSize  = 64U;
    ro_cls->name          = interned_name;

    meta->isa        = &_OBJC_METACLASS_$_NSObject;
    meta->superclass = (super_cls && super_cls->isa) ? super_cls->isa : &_OBJC_METACLASS_$_NSObject;
    meta->data_ptr   = (uint64_t)(uintptr_t)ro_meta;

    cls->isa         = meta;
    cls->superclass  = super_cls;
    cls->data_ptr    = (uint64_t)(uintptr_t)ro_cls;

    g_class_by_name[interned_name] = cls;
    return cls;
}

extern "C" void oh2_objc_register_instance_method(const char *cls_name, const char *sel_name, void *imp) {
    if (!cls_name || !sel_name || !imp) return;
    if (g_symbol_table.empty()) {
        oh2_symbol_resolver_init(nullptr);
    }
    DarwinObjCClass *cls = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_objc_mutex);
        cls = ensure_dynamic_class_locked(cls_name, "NSObject");
    }
    if (cls) {
        register_instance_method(cls, sel_name, imp);
    }
}

extern "C" void oh2_objc_register_class_method(const char *cls_name, const char *sel_name, void *imp) {
    if (!cls_name || !sel_name || !imp) return;
    if (g_symbol_table.empty()) {
        oh2_symbol_resolver_init(nullptr);
    }
    DarwinObjCClass *cls = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_objc_mutex);
        cls = ensure_dynamic_class_locked(cls_name, "NSObject");
    }
    if (cls) {
        register_class_method(cls, sel_name, imp);
    }
}

extern "C" void *oh2_objc_ensure_class(const char *cls_name, const char *super_name) {
    if (!cls_name) return &_OBJC_CLASS_$_NSObject;
    if (g_symbol_table.empty()) {
        oh2_symbol_resolver_init(nullptr);
    }
    std::lock_guard<std::mutex> lk(g_objc_mutex);
    return (void *)ensure_dynamic_class_locked(cls_name, super_name ? super_name : "NSObject");
}

extern "C" const char *oh2_objc_object_class_name(const void *obj) {
    if (!obj || !is_valid_class_ptr(obj)) return "";
    uintptr_t raw_isa = *(const uintptr_t *)obj;
    if ((raw_isa & 1ULL) != 0) raw_isa &= 0x0000000ffffffff8ULL;
    const DarwinObjCClass *cls = (const DarwinObjCClass *)raw_isa;
    if (!is_valid_class_ptr(cls)) return "";
    return class_get_name_raw(cls);
}

extern "C" void *oh2_objc_get_class(const char *cls_name) {
    if (!cls_name) return nullptr;
    if (g_symbol_table.empty()) {
        oh2_symbol_resolver_init(nullptr);
    }
    std::lock_guard<std::mutex> lk(g_objc_mutex);
    auto it = g_class_by_name.find(cls_name);
    return (it != g_class_by_name.end()) ? (void *)it->second : nullptr;
}

extern "C" void *oh2_objc_alloc_instance(void *cls, size_t extra_bytes) {
    return alloc_objc_instance((DarwinObjCClass *)cls, extra_bytes);
}

extern "C" void *oh2_objc_create_string(const char *utf8) {
    return (void *)create_darwin_cfstring_cstr(utf8);
}

extern "C" void *oh2_objc_create_string_len(const char *utf8, size_t len) {
    return (void *)create_darwin_cfstring(utf8, len);
}

extern "C" const char *oh2_objc_intern_selector(const char *sel_name) {
    std::lock_guard<std::mutex> lk(g_objc_mutex);
    return intern_selector(sel_name);
}

extern "C" void *oh2_objc_lookup_imp(void *self, const char *sel) {
    return darwin_objc_lookup_imp(self, sel);
}

extern "C" void *oh2_objc_lookup_super2_imp(void *sup, const char *sel) {
    return darwin_objc_lookup_super2_imp(sup, sel);
}

extern "C" int oh2_objc_is_block(const void *obj) {
    if (!obj) return 0;
    uintptr_t v = (uintptr_t)obj;
    if (v < 0x10000ULL || (v & 0x7ULL) != 0) return 0;
    const void *isa = *(void * const *)obj;
    return (isa == (const void *)&__NSConcreteStackBlock ||
            isa == (const void *)&__NSConcreteMallocBlock ||
            isa == (const void *)&__NSConcreteGlobalBlock) ? 1 : 0;
}

extern "C" void *oh2_objc_get_malloc_block_isa(void) {
    return (void *)&__NSConcreteMallocBlock;
}

extern "C" void oh2_objc_register_block_methods(void *copy_imp, void *retain_imp, void *release_imp,
                                                void *global_retain_imp, void *global_release_imp) {
    if (copy_imp) {
        register_instance_method(&__NSConcreteStackBlock,  "copy", copy_imp);
        register_instance_method(&__NSConcreteMallocBlock, "copy", copy_imp);
    }
    if (retain_imp) {
        register_instance_method(&__NSConcreteStackBlock,  "retain", retain_imp);
        register_instance_method(&__NSConcreteMallocBlock, "retain", retain_imp);
    }
    if (release_imp) {
        register_instance_method(&__NSConcreteStackBlock,  "release", release_imp);
        register_instance_method(&__NSConcreteMallocBlock, "release", release_imp);
    }
    if (global_retain_imp) {
        register_instance_method(&__NSConcreteGlobalBlock, "copy",   global_retain_imp);
        register_instance_method(&__NSConcreteGlobalBlock, "retain", global_retain_imp);
    }
    if (global_release_imp) {
        register_instance_method(&__NSConcreteGlobalBlock, "release", global_release_imp);
    }
}

extern "C" int oh2_objc_is_heap_object(const void *obj) {
    return get_heap_prefix(obj) != nullptr ? 1 : 0;
}

extern "C" int32_t oh2_objc_get_refcount(const void *obj) {
    const DarwinObjCPrefix *pfx = get_heap_prefix(obj);
    if (!pfx) return -1;
    return __atomic_load_n(&pfx->refcount, __ATOMIC_RELAXED);
}

extern "C" int32_t oh2_objc_add_refcount(void *obj, int32_t delta) {
    DarwinObjCPrefix *pfx = get_heap_prefix(obj);
    if (!pfx) return -1;
    if (pfx->obj_flags & OH2_OBJC_FLAG_IMMORTAL) {
        return __atomic_load_n(&pfx->refcount, __ATOMIC_RELAXED);
    }
    return __atomic_add_fetch(&pfx->refcount, delta, __ATOMIC_RELAXED);
}

extern "C" void oh2_objc_set_dealloc(void *obj, void (*dealloc_fn)(void *obj)) {
    DarwinObjCPrefix *pfx = get_heap_prefix(obj);
    if (pfx) {
        pfx->custom_dealloc = dealloc_fn;
    }
}

extern "C" void oh2_objc_mark_immortal(void *obj) {
    DarwinObjCPrefix *pfx = get_heap_prefix(obj);
    if (pfx) {
        pfx->obj_flags |= OH2_OBJC_FLAG_IMMORTAL;
    }
}

extern "C" void oh2_objc_register_autorelease_hook(void *(*hook)(void *obj)) {
    g_autorelease_hook = hook;
}

/* Counterpart of oh2_objc_release_object. Sending -retain instead would be wrong:
   singletons override it to do nothing. */
extern "C" void *oh2_objc_retain_object(void *obj) { return darwin_objc_retain(obj); }

/* Weak references: object -> every slot that points at it, cleared before dealloc. */
static std::mutex g_weak_mutex;
static std::unordered_map<void *, std::vector<void **>> g_weak_slots;

static void weak_unlink_locked(void **slot) {
    auto it = *slot ? g_weak_slots.find(*slot) : g_weak_slots.end();
    if (it == g_weak_slots.end()) return;
    auto &v = it->second;
    v.erase(std::remove(v.begin(), v.end(), slot), v.end());
    if (v.empty()) g_weak_slots.erase(it);
}

extern "C" void *oh2_objc_weak_store(void **slot, void *obj, int slot_is_initialized) {
    if (!slot) return obj;
    std::lock_guard<std::mutex> lk(g_weak_mutex);
    if (slot_is_initialized) weak_unlink_locked(slot);
    DarwinObjCPrefix *pfx = get_heap_prefix(obj);
    if (pfx && (pfx->obj_flags & OH2_OBJC_FLAG_DEALLOCATING)) obj = nullptr;
    *slot = obj;
    if (obj && pfx) {
        __atomic_or_fetch(&pfx->obj_flags, OH2_OBJC_FLAG_WEAK_REFERENCED, __ATOMIC_RELAXED);
        g_weak_slots[obj].push_back(slot);
    }
    return obj;
}

extern "C" void *oh2_objc_weak_load_retained(void **slot) {
    if (!slot) return nullptr;
    std::lock_guard<std::mutex> lk(g_weak_mutex);
    void *obj = *slot;
    DarwinObjCPrefix *pfx = get_heap_prefix(obj);
    if (!pfx || (pfx->obj_flags & OH2_OBJC_FLAG_IMMORTAL)) return obj;
    int32_t rc = __atomic_load_n(&pfx->refcount, __ATOMIC_RELAXED);
    while (rc > 0 && !(pfx->obj_flags & OH2_OBJC_FLAG_DEALLOCATING)) {
        if (__atomic_compare_exchange_n(&pfx->refcount, &rc, rc + 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return obj;
    }
    return nullptr;
}

extern "C" int oh2_objc_responds(void *obj, const char *sel) {
    return obj && sel && darwin_objc_lookup_imp(obj, sel) != (void *)&darwin_objc_fallback_imp;
}

extern "C" std::vector<void *> *oh2_objc_array_storage(void *obj, bool create) {
    DarwinObjCPrefix *pfx = get_heap_prefix(obj);
    if (pfx && !pfx->cpp_array && create) pfx->cpp_array = new std::vector<void *>();
    return pfx ? pfx->cpp_array : nullptr;
}

extern "C" std::unordered_map<std::string, void *> *oh2_objc_dict_storage(void *obj, bool create) {
    DarwinObjCPrefix *pfx = get_heap_prefix(obj);
    if (pfx && !pfx->cpp_dict && create) pfx->cpp_dict = new std::unordered_map<std::string, void *>();
    return pfx ? pfx->cpp_dict : nullptr;
}

extern "C" void oh2_objc_release_object(void *obj) {
    if (!obj) return;
    uintptr_t v = (uintptr_t)obj;
    if (v >= 0x10000ULL && (v & 0x7ULL) == 0 && __builtin_expect(is_block_fast(obj), 0)) {
        typedef void (*brel_t)(const void *);
        static brel_t fn = (brel_t)darwin_resolve_symbol(nullptr, "__Block_release");
        if (fn) fn(obj);
        return;
    }
    DarwinObjCPrefix *pfx = get_heap_prefix(obj);
    if (!pfx || (pfx->obj_flags & (OH2_OBJC_FLAG_IMMORTAL | OH2_OBJC_FLAG_DEALLOCATING))) {
        return;
    }
    int32_t rc = __atomic_sub_fetch(&pfx->refcount, 1, __ATOMIC_ACQ_REL);
    if (rc == 0) {
        pfx->obj_flags |= OH2_OBJC_FLAG_DEALLOCATING;
        if (pfx->obj_flags & OH2_OBJC_FLAG_WEAK_REFERENCED) {
            std::lock_guard<std::mutex> lk(g_weak_mutex);
            auto it = g_weak_slots.find(obj);
            if (it != g_weak_slots.end()) {
                for (void **slot : it->second) if (*slot == obj) *slot = nullptr;
                g_weak_slots.erase(it);
            }
        }
        __atomic_store_n(&pfx->refcount, 1, __ATOMIC_RELAXED);
        void (*dealloc_fn)(void *) = pfx->custom_dealloc;
        pfx->custom_dealloc = nullptr;
        if (dealloc_fn) {
            dealloc_fn(obj);
        } else {
            static const char *s_dealloc_sel = nullptr;
            static const char *s_cxx_destruct_sel = nullptr;
            if (!s_dealloc_sel) s_dealloc_sel = oh2_objc_intern_selector("dealloc");
            if (!s_cxx_destruct_sel) s_cxx_destruct_sel = oh2_objc_intern_selector(".cxx_destruct");
            void *imp = darwin_objc_lookup_imp(obj, s_dealloc_sel);
            if (imp && imp != (void *)&imp_nsobject_dealloc && imp != (void *)&darwin_objc_fallback_imp) {
                typedef void (*dealloc_imp_t)(void *, const char *);
                ((dealloc_imp_t)imp)(obj, s_dealloc_sel);
            }
            /* Run ARC/C++ .cxx_destruct up the class hierarchy (releases strong ivars like NSCondition) */
            uintptr_t raw_isa = *(uintptr_t *)obj;
            if ((raw_isa & 1ULL) != 0) raw_isa &= 0x0000000ffffffff8ULL;
            const DarwinObjCClass *cur = (const DarwinObjCClass *)raw_isa;
            int depth = 0;
            while (cur && is_valid_class_ptr(cur) && depth++ < 32) {
                void *d_imp = nullptr;
                auto it_c = g_method_table.find(cur);
                if (it_c != g_method_table.end()) {
                    auto it_m = it_c->second.find(s_cxx_destruct_sel);
                    if (it_m != it_c->second.end()) d_imp = it_m->second;
                }
                if (!d_imp) {
                    auto it_cs = g_method_table_str.find(cur);
                    if (it_cs != g_method_table_str.end()) {
                        auto it_ms = it_cs->second.find(s_cxx_destruct_sel);
                        if (it_ms != it_cs->second.end()) d_imp = it_ms->second;
                    }
                }
                if (d_imp) {
                    typedef void (*destruct_imp_t)(void *, const char *);
                    ((destruct_imp_t)d_imp)(obj, s_cxx_destruct_sel);
                }
                cur = cur->superclass;
            }
        }
        if (pfx->cpp_array) for (void *item : *pfx->cpp_array) darwin_objc_release(item);
        if (pfx->cpp_dict) for (auto &kv : *pfx->cpp_dict) darwin_objc_release(kv.second);
        pfx->magic = 0;
        delete pfx->cpp_str;
        delete pfx->cpp_array;
        delete pfx->cpp_dict;
        free(pfx);
    }
}

extern "C" void oh2_objc_set_bundle_root(const char *path) {
    if (path && path[0]) {
        g_bundle_root = path;
    }
}

extern "C" const char *oh2_objc_get_bundle_root(void) {
    return g_bundle_root.c_str();
}

extern "C" void *oh2_objc_array_create(const void **items, size_t count) {
    return darwin_CFArrayCreate(nullptr, items, (int64_t)count, nullptr);
}

extern "C" void oh2_objc_array_add(void *arr, void *item) {
    imp_nsmutablearray_addObject(arr, "addObject:", item);
}

extern "C" size_t oh2_objc_array_count(const void *arr) {
    int64_t c = darwin_CFArrayGetCount(arr);
    return c > 0 ? (size_t)c : 0;
}

extern "C" void *oh2_objc_array_get(const void *arr, size_t idx) {
    return const_cast<void *>(darwin_CFArrayGetValueAtIndex(arr, (int64_t)idx));
}

extern "C" void *oh2_objc_dict_create(void) {
    return imp_nsdict_dictionary(&_OBJC_CLASS_$_NSMutableDictionary, "dictionary");
}

extern "C" void oh2_objc_dict_set(void *dict, const char *key, void *val) {
    DarwinObjCPrefix *pfx = get_heap_prefix(dict);
    if (!pfx || !key || !val) return;
    if (!pfx->cpp_dict) pfx->cpp_dict = new std::unordered_map<std::string, void *>();
    darwin_objc_retain(val);
    void *&slot = (*pfx->cpp_dict)[key];
    void *prev = slot;
    slot = val;
    if (prev) darwin_objc_release(prev);
}

extern "C" void *oh2_objc_dict_get(const void *dict, const char *key) {
    const DarwinObjCPrefix *pfx = get_heap_prefix(dict);
    if (!pfx || !pfx->cpp_dict || !key) return nullptr;
    auto it = pfx->cpp_dict->find(key);
    return (it != pfx->cpp_dict->end()) ? it->second : nullptr;
}

extern "C" size_t oh2_objc_dict_count(const void *dict) {
    const DarwinObjCPrefix *pfx = get_heap_prefix(dict);
    return (pfx && pfx->cpp_dict) ? pfx->cpp_dict->size() : 0;
}

extern "C" void *oh2_objc_dict_all_keys(const void *dict) {
    const DarwinObjCPrefix *pfx = get_heap_prefix(dict);
    if (!pfx || !pfx->cpp_dict) return oh2_objc_array_create(nullptr, 0);
    std::vector<const void *> keys;
    keys.reserve(pfx->cpp_dict->size());
    for (const auto &kv : *pfx->cpp_dict) {
        keys.push_back(oh2_objc_create_string(kv.first.c_str()));
    }
    void *arr = oh2_objc_array_create(keys.empty() ? nullptr : keys.data(), keys.size());
    for (const void *k : keys) oh2_objc_release_object(const_cast<void *>(k));
    return arr;
}

extern "C" void *oh2_objc_data_create(const void *bytes, size_t len) {
    return darwin_CFDataCreateWithBytesNoCopy(nullptr, (const uint8_t *)bytes, (int64_t)len, nullptr);
}

extern "C" const void *oh2_objc_data_bytes(const void *data) {
    return darwin_CFDataGetBytePtr(data);
}

extern "C" size_t oh2_objc_data_length(const void *data) {
    int64_t n = darwin_CFDataGetLength(data);
    return n > 0 ? (size_t)n : 0;
}
