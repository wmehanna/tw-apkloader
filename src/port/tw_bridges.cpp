#include "macho_loader.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

extern "C" void oh2_objc_msgSend(void);

namespace {

struct TwCFString {
    void *isa;
    uint32_t flags;
    uint32_t dynamic_tag;
    const char *cstr;
    uint64_t length;
};

#define TW_CFSTRING(name, lit) \
    static TwCFString name##_storage = { nullptr, 0x07c8U, 0U, lit, sizeof(lit) - 1 }; \
    static TwCFString *name = &name##_storage;

TW_CFSTRING(_AVAudioEngineConfigurationChangeNotification, "AVAudioEngineConfigurationChangeNotification")
TW_CFSTRING(_AVAudioSessionCategoryAmbient, "AVAudioSessionCategoryAmbient")
TW_CFSTRING(_AVAudioSessionInterruptionNotification, "AVAudioSessionInterruptionNotification")
TW_CFSTRING(_AVAudioSessionInterruptionTypeKey, "AVAudioSessionInterruptionTypeKey")
TW_CFSTRING(_AVAudioSessionMediaServicesWereResetNotification, "AVAudioSessionMediaServicesWereResetNotification")
TW_CFSTRING(_AVAudioSessionRouteChangeNotification, "AVAudioSessionRouteChangeNotification")
TW_CFSTRING(_AVAudioSessionRouteChangePreviousRouteKey, "AVAudioSessionRouteChangePreviousRouteKey")
TW_CFSTRING(_AVAudioSessionRouteChangeReasonKey, "AVAudioSessionRouteChangeReasonKey")
TW_CFSTRING(_AVLayerVideoGravityResizeAspectFill, "AVLayerVideoGravityResizeAspectFill")
TW_CFSTRING(_AVPlayerItemDidPlayToEndTimeNotification, "AVPlayerItemDidPlayToEndTimeNotification")
TW_CFSTRING(_UIApplicationWillEnterForegroundNotification, "UIApplicationWillEnterForegroundNotification")
TW_CFSTRING(_UIApplicationWillResignActiveNotification, "UIApplicationWillResignActiveNotification")
TW_CFSTRING(_UIDeviceOrientationDidChangeNotification, "UIDeviceOrientationDidChangeNotification")
TW_CFSTRING(_GKPlayerAuthenticationDidChangeNotificationName, "GKPlayerAuthenticationDidChangeNotificationName")
TW_CFSTRING(_NSLocalizedDescriptionKey, "NSLocalizedDescriptionKey")
TW_CFSTRING(_NSLocalizedFailureReasonErrorKey, "NSLocalizedFailureReasonErrorKey")
TW_CFSTRING(_NSPOSIXErrorDomain, "NSPOSIXErrorDomain")
TW_CFSTRING(_NSUbiquitousKeyValueStoreChangeReasonKey, "NSUbiquitousKeyValueStoreChangeReasonKey")
TW_CFSTRING(_NSUbiquitousKeyValueStoreChangedKeysKey, "NSUbiquitousKeyValueStoreChangedKeysKey")
TW_CFSTRING(_NSUbiquitousKeyValueStoreDidChangeExternallyNotification, "NSUbiquitousKeyValueStoreDidChangeExternallyNotification")
TW_CFSTRING(_NSUserActivityTypeBrowsingWeb, "NSUserActivityTypeBrowsingWeb")
TW_CFSTRING(_NSDefaultRunLoopMode, "NSDefaultRunLoopMode")
TW_CFSTRING(_NSInternalInconsistencyException, "NSInternalInconsistencyException")
TW_CFSTRING(_kCFRunLoopDefaultMode, "kCFRunLoopDefaultMode")
TW_CFSTRING(_kCFStreamPropertyShouldCloseNativeSocket, "kCFStreamPropertyShouldCloseNativeSocket")
TW_CFSTRING(_kEAGLColorFormatRGBA8, "kEAGLColorFormatRGBA8")
TW_CFSTRING(_kEAGLDrawablePropertyColorFormat, "kEAGLDrawablePropertyColorFormat")
TW_CFSTRING(_kEAGLDrawablePropertyRetainedBacking, "kEAGLDrawablePropertyRetainedBacking")
TW_CFSTRING(_kCAFillModeBoth, "kCAFillModeBoth")

static double _UIWindowLevelAlert = 0.0;
static void *_kCFBooleanFalse = nullptr;
static void *_kCFTypeDictionaryKeyCallBacks = nullptr;
static void *_kCFTypeDictionaryValueCallBacks = nullptr;
static void *_dispatch_source_type_read = nullptr;
static void *_dispatch_source_type_timer = nullptr;
static void *_dispatch_source_type_write = nullptr;

static void *msg0(void *obj, const char *sel) {
    typedef void *(*fn_t)(void *, const char *);
    return ((fn_t)oh2_objc_msgSend)(obj, sel);
}
static void *msg1(void *obj, const char *sel, void *a) {
    typedef void *(*fn_t)(void *, const char *, void *);
    return ((fn_t)oh2_objc_msgSend)(obj, sel, a);
}
static void *msg2(void *obj, const char *sel, void *a, void *b) {
    typedef void *(*fn_t)(void *, const char *, void *, void *);
    return ((fn_t)oh2_objc_msgSend)(obj, sel, a, b);
}

static void tw_register_class(const char *name, const char *super_name) {
    void *cls = oh2_objc_ensure_class(name, super_name);
    void *meta = cls ? *(void **)cls : nullptr;
    std::string sym = std::string("_OBJC_CLASS_$_") + name;
    oh2_symbol_register_override(sym.c_str(), cls);
    std::string msym = std::string("_OBJC_METACLASS_$_") + name;
    oh2_symbol_register_override(msym.c_str(), meta);
}

/* CFDictionary helpers */
static void *tw_CFDictionaryCreateMutable(void *alloc, uint64_t capacity, const void *keycb, const void *valcb) {
    (void)alloc; (void)capacity; (void)keycb; (void)valcb;
    void *cls = oh2_objc_get_class("NSMutableDictionary");
    if (!cls) cls = oh2_objc_ensure_class("NSMutableDictionary", "NSDictionary");
    void *d = msg0(cls, "alloc");
    d = msg0(d, "init");
    return d;
}
static void tw_CFDictionarySetValue(void *dict, void *key, void *value) {
    if (dict && key && value) msg2(dict, "setObject:forKey:", value, key);
}
static void tw_CFDictionaryRemoveValue(void *dict, void *key) {
    if (dict && key) msg1(dict, "removeObjectForKey:", key);
}

/* Foundation helpers */
static void *tw_NSSelectorFromString(void *name) {
    char scratch[256];
    const char *s = darwin_cfstring_utf8(name, scratch, sizeof(scratch));
    if (!s) return nullptr;
    return (void *)oh2_objc_intern_selector(s);
}

static void tw_netservice_publish(void *self, const char *sel) { (void)self; (void)sel; }
static void tw_netservice_stop(void *self, const char *sel) { (void)self; (void)sel; }
static void *tw_netservicebrowser_init(void *self, const char *sel) { (void)sel; return self; }
static void tw_netservicebrowser_searchForServices(void *self, const char *sel, void *domain) { (void)self; (void)sel; (void)domain; }
static void tw_netservicebrowser_stop(void *self, const char *sel) { (void)self; (void)sel; }

/* CF streams / runloop stubs */
static void tw_CFReadStreamClose(void *s) { (void)s; }
static void *tw_CFReadStreamCopyError(void *s) { (void)s; return nullptr; }
static uint64_t tw_CFReadStreamOpen(void *s) { (void)s; return 0; }
static void tw_CFReadStreamScheduleWithRunLoop(void *s, void *rl, void *mode) { (void)s; (void)rl; (void)mode; }
static void tw_CFReadStreamSetClient(void *s, uint64_t events, void *cb, void *ctx) { (void)s; (void)events; (void)cb; (void)ctx; }
static uint64_t tw_CFReadStreamSetProperty(void *s, void *key, void *val) { (void)s; (void)key; (void)val; return 0; }
static void tw_CFReadStreamUnscheduleFromRunLoop(void *s, void *rl, void *mode) { (void)s; (void)rl; (void)mode; }
static void *tw_CFRunLoopGetCurrent(void) { return nullptr; }
static void tw_CFStreamCreatePairWithSocket(void *alloc, int fd, void **read, void **write) { (void)alloc; (void)fd; if (read) *read = nullptr; if (write) *write = nullptr; }
static void tw_CFWriteStreamClose(void *s) { (void)s; }
static void *tw_CFWriteStreamCopyError(void *s) { (void)s; return nullptr; }
static uint64_t tw_CFWriteStreamOpen(void *s) { (void)s; return 0; }
static void tw_CFWriteStreamScheduleWithRunLoop(void *s, void *rl, void *mode) { (void)s; (void)rl; (void)mode; }
static void tw_CFWriteStreamSetClient(void *s, uint64_t events, void *cb, void *ctx) { (void)s; (void)events; (void)cb; (void)ctx; }
static uint64_t tw_CFWriteStreamSetProperty(void *s, void *key, void *val) { (void)s; (void)key; (void)val; return 0; }
static void tw_CFWriteStreamUnscheduleFromRunLoop(void *s, void *rl, void *mode) { (void)s; (void)rl; (void)mode; }

/* libSystem / ObjC / dispatch */
static void tw_chkstk_darwin(void) { }
static void *tw_Znwm(size_t n) { return malloc(n); }
static void tw_ZdlPv(void *p) { free(p); }
static void *tw_objc_alloc_init(void *cls) {
    if (!cls) return nullptr;
    void *obj = msg0(cls, "alloc");
    return obj ? msg0(obj, "init") : nullptr;
}
static int tw_objc_personality_v0(int version, int actions, uint64_t cls, void *obj, void *ctx) { (void)version; (void)actions; (void)cls; (void)obj; (void)ctx; return 0; }
static void tw_dispatch_resume(void *obj) { (void)obj; }
static void tw_dispatch_suspend(void *obj) { (void)obj; }
static void tw_dispatch_source_cancel(void *src) { (void)src; }
static void *tw_dispatch_source_create(void *type, uint64_t idx, uint64_t flags, void *q) { (void)type; (void)idx; (void)flags; (void)q; return nullptr; }
static uint64_t tw_dispatch_source_get_data(void *src) { (void)src; return 0; }
static void tw_dispatch_source_set_cancel_handler(void *src, void *handler) { (void)src; (void)handler; }
static void tw_dispatch_source_set_event_handler(void *src, void *handler) { (void)src; (void)handler; }
static void tw_dispatch_source_set_timer(void *src, uint64_t start, uint64_t interval, uint64_t leeway) { (void)src; (void)start; (void)interval; (void)leeway; }

/* UIKit / AVFoundation classes that OH2Recomp does not define */
static void tw_register_missing_classes(void) {
    tw_register_class("NSValue", "NSObject");
    tw_register_class("NSKeyedArchiver", "NSObject");
    tw_register_class("NSKeyedUnarchiver", "NSObject");
    tw_register_class("NSUbiquitousKeyValueStore", "NSObject");
    tw_register_class("NSURLComponents", "NSObject");
    tw_register_class("NSPropertyListSerialization", "NSObject");
    tw_register_class("NSHashTable", "NSObject");
    tw_register_class("NSNetService", "NSObject");
    tw_register_class("NSNetServiceBrowser", "NSObject");
    tw_register_class("UITextField", "UIResponder");
    tw_register_class("UIWindowScene", "NSObject");
    tw_register_class("UIStoryboard", "NSObject");
    tw_register_class("AVAudioEngine", "NSObject");
    tw_register_class("AVAudioPlayerNode", "NSObject");
    tw_register_class("AVAudioEnvironmentNode", "NSObject");
    tw_register_class("AVAudioFormat", "NSObject");
    tw_register_class("AVAudioFile", "NSObject");
    tw_register_class("AVAudioPCMBuffer", "NSObject");
    tw_register_class("AVPlayerLayer", "NSObject");
    tw_register_class("CABasicAnimation", "NSObject");
    tw_register_class("CATransaction", "NSObject");
    tw_register_class("CAEAGLLayer", "NSObject");
    tw_register_class("EAGLContext", "NSObject");
    tw_register_class("GKGameCenterViewController", "NSObject");
    tw_register_class("NSMutableDictionary", "NSDictionary");
    tw_register_class("NSDictionary", "NSObject");
    tw_register_class("NSMutableArray", "NSArray");
    tw_register_class("NSArray", "NSObject");
    tw_register_class("NSData", "NSObject");
    tw_register_class("NSDate", "NSObject");
    tw_register_class("NSNumber", "NSObject");
    tw_register_class("NSBundle", "NSObject");
    tw_register_class("NSFileManager", "NSObject");
    tw_register_class("NSUserDefaults", "NSObject");
    tw_register_class("NSNotificationCenter", "NSObject");
    tw_register_class("NSDateFormatter", "NSObject");
    tw_register_class("NSCharacterSet", "NSObject");
    tw_register_class("NSException", "NSObject");
    tw_register_class("NSTimer", "NSObject");
    tw_register_class("NSSet", "NSObject");
    tw_register_class("NSNumberFormatter", "NSObject");
    tw_register_class("NSAssertionHandler", "NSObject");
    tw_register_class("NSError", "NSObject");
    tw_register_class("NSThread", "NSObject");
    tw_register_class("NSMutableString", "NSString");
    tw_register_class("NSString", "NSObject");
    tw_register_class("NSURL", "NSObject");
    tw_register_class("NSRunLoop", "NSObject");
    tw_register_class("NSCalendar", "NSObject");
    tw_register_class("NSOperationQueue", "NSObject");
    tw_register_class("NSAutoreleasePool", "NSObject");
    tw_register_class("UIScreen", "NSObject");
    tw_register_class("UIDevice", "NSObject");
    tw_register_class("UIApplication", "UIResponder");
    tw_register_class("UIWindow", "UIResponder");
    tw_register_class("UIView", "UIResponder");
    tw_register_class("UIViewController", "UIResponder");
    tw_register_class("UIResponder", "NSObject");
    tw_register_class("UIImage", "NSObject");
    tw_register_class("UIAlertController", "UIViewController");
    tw_register_class("UIAlertAction", "NSObject");
    tw_register_class("SKStoreReviewController", "NSObject");
    tw_register_class("SKPaymentQueue", "NSObject");
    tw_register_class("SKProductsRequest", "NSObject");
    tw_register_class("SKPayment", "NSObject");
    tw_register_class("GKLocalPlayer", "NSObject");
    tw_register_class("GKLeaderboard", "NSObject");
    tw_register_class("GKScore", "NSObject");
    tw_register_class("GKAchievement", "NSObject");
    tw_register_class("GKAchievementDescription", "NSObject");
    tw_register_class("CMMotionManager", "NSObject");
    tw_register_class("AVAudioSession", "NSObject");
    tw_register_class("AVAudioPlayer", "NSObject");
    tw_register_class("AVPlayer", "NSObject");
}

static void tw_register_bridge_methods(void) {
    oh2_objc_register_instance_method("NSNetService", "publish", (void *)&tw_netservice_publish);
    oh2_objc_register_instance_method("NSNetService", "stop", (void *)&tw_netservice_stop);
    oh2_objc_register_instance_method("NSNetServiceBrowser", "init", (void *)&tw_netservicebrowser_init);
    oh2_objc_register_instance_method("NSNetServiceBrowser", "searchForServicesOfType:inDomain:", (void *)&tw_netservicebrowser_searchForServices);
    oh2_objc_register_instance_method("NSNetServiceBrowser", "stop", (void *)&tw_netservicebrowser_stop);
}

} // namespace

extern "C" void tw_foundation_init(void);

extern "C" void tw_bridges_init(void) {
    tw_register_missing_classes();
    tw_register_bridge_methods();
    tw_foundation_init();

    /* constants */
    oh2_symbol_register_override("_AVAudioEngineConfigurationChangeNotification", (void *)&_AVAudioEngineConfigurationChangeNotification);
    oh2_symbol_register_override("_AVAudioSessionCategoryAmbient", (void *)&_AVAudioSessionCategoryAmbient);
    oh2_symbol_register_override("_AVAudioSessionInterruptionNotification", (void *)&_AVAudioSessionInterruptionNotification);
    oh2_symbol_register_override("_AVAudioSessionInterruptionTypeKey", (void *)&_AVAudioSessionInterruptionTypeKey);
    oh2_symbol_register_override("_AVAudioSessionMediaServicesWereResetNotification", (void *)&_AVAudioSessionMediaServicesWereResetNotification);
    oh2_symbol_register_override("_AVAudioSessionRouteChangeNotification", (void *)&_AVAudioSessionRouteChangeNotification);
    oh2_symbol_register_override("_AVAudioSessionRouteChangePreviousRouteKey", (void *)&_AVAudioSessionRouteChangePreviousRouteKey);
    oh2_symbol_register_override("_AVAudioSessionRouteChangeReasonKey", (void *)&_AVAudioSessionRouteChangeReasonKey);
    oh2_symbol_register_override("_AVLayerVideoGravityResizeAspectFill", (void *)&_AVLayerVideoGravityResizeAspectFill);
    oh2_symbol_register_override("_AVPlayerItemDidPlayToEndTimeNotification", (void *)&_AVPlayerItemDidPlayToEndTimeNotification);
    oh2_symbol_register_override("_UIApplicationWillEnterForegroundNotification", (void *)&_UIApplicationWillEnterForegroundNotification);
    oh2_symbol_register_override("_UIApplicationWillResignActiveNotification", (void *)&_UIApplicationWillResignActiveNotification);
    oh2_symbol_register_override("_UIDeviceOrientationDidChangeNotification", (void *)&_UIDeviceOrientationDidChangeNotification);
    oh2_symbol_register_override("_UIWindowLevelAlert", (void *)&_UIWindowLevelAlert);
    oh2_symbol_register_override("_kCAFillModeBoth", (void *)&_kCAFillModeBoth);
    oh2_symbol_register_override("_GKPlayerAuthenticationDidChangeNotificationName", (void *)&_GKPlayerAuthenticationDidChangeNotificationName);
    oh2_symbol_register_override("_NSLocalizedDescriptionKey", (void *)&_NSLocalizedDescriptionKey);
    oh2_symbol_register_override("_NSLocalizedFailureReasonErrorKey", (void *)&_NSLocalizedFailureReasonErrorKey);
    oh2_symbol_register_override("_NSPOSIXErrorDomain", (void *)&_NSPOSIXErrorDomain);
    oh2_symbol_register_override("_NSUbiquitousKeyValueStoreChangeReasonKey", (void *)&_NSUbiquitousKeyValueStoreChangeReasonKey);
    oh2_symbol_register_override("_NSUbiquitousKeyValueStoreChangedKeysKey", (void *)&_NSUbiquitousKeyValueStoreChangedKeysKey);
    oh2_symbol_register_override("_NSUbiquitousKeyValueStoreDidChangeExternallyNotification", (void *)&_NSUbiquitousKeyValueStoreDidChangeExternallyNotification);
    oh2_symbol_register_override("_NSUserActivityTypeBrowsingWeb", (void *)&_NSUserActivityTypeBrowsingWeb);
    oh2_symbol_register_override("_NSDefaultRunLoopMode", (void *)&_NSDefaultRunLoopMode);
    oh2_symbol_register_override("_NSInternalInconsistencyException", (void *)&_NSInternalInconsistencyException);
    oh2_symbol_register_override("_kCFBooleanFalse", (void *)&_kCFBooleanFalse);
    oh2_symbol_register_override("_kCFRunLoopDefaultMode", (void *)&_kCFRunLoopDefaultMode);
    oh2_symbol_register_override("_kCFStreamPropertyShouldCloseNativeSocket", (void *)&_kCFStreamPropertyShouldCloseNativeSocket);
    oh2_symbol_register_override("_kCFTypeDictionaryKeyCallBacks", (void *)&_kCFTypeDictionaryKeyCallBacks);
    oh2_symbol_register_override("_kCFTypeDictionaryValueCallBacks", (void *)&_kCFTypeDictionaryValueCallBacks);
    oh2_symbol_register_override("_kEAGLColorFormatRGBA8", (void *)&_kEAGLColorFormatRGBA8);
    oh2_symbol_register_override("_kEAGLDrawablePropertyColorFormat", (void *)&_kEAGLDrawablePropertyColorFormat);
    oh2_symbol_register_override("_kEAGLDrawablePropertyRetainedBacking", (void *)&_kEAGLDrawablePropertyRetainedBacking);
    oh2_symbol_register_override("__dispatch_source_type_read", (void *)&_dispatch_source_type_read);
    oh2_symbol_register_override("__dispatch_source_type_timer", (void *)&_dispatch_source_type_timer);
    oh2_symbol_register_override("__dispatch_source_type_write", (void *)&_dispatch_source_type_write);

    /* Foundation / libSystem / ObjC / dispatch */
    oh2_symbol_register_override("_NSSelectorFromString", (void *)&tw_NSSelectorFromString);
    oh2_symbol_register_override("_CFDictionaryCreateMutable", (void *)&tw_CFDictionaryCreateMutable);
    oh2_symbol_register_override("_CFDictionarySetValue", (void *)&tw_CFDictionarySetValue);
    oh2_symbol_register_override("_CFDictionaryRemoveValue", (void *)&tw_CFDictionaryRemoveValue);
    oh2_symbol_register_override("_CFReadStreamClose", (void *)&tw_CFReadStreamClose);
    oh2_symbol_register_override("_CFReadStreamCopyError", (void *)&tw_CFReadStreamCopyError);
    oh2_symbol_register_override("_CFReadStreamOpen", (void *)&tw_CFReadStreamOpen);
    oh2_symbol_register_override("_CFReadStreamScheduleWithRunLoop", (void *)&tw_CFReadStreamScheduleWithRunLoop);
    oh2_symbol_register_override("_CFReadStreamSetClient", (void *)&tw_CFReadStreamSetClient);
    oh2_symbol_register_override("_CFReadStreamSetProperty", (void *)&tw_CFReadStreamSetProperty);
    oh2_symbol_register_override("_CFReadStreamUnscheduleFromRunLoop", (void *)&tw_CFReadStreamUnscheduleFromRunLoop);
    oh2_symbol_register_override("_CFRunLoopGetCurrent", (void *)&tw_CFRunLoopGetCurrent);
    oh2_symbol_register_override("_CFStreamCreatePairWithSocket", (void *)&tw_CFStreamCreatePairWithSocket);
    oh2_symbol_register_override("_CFWriteStreamClose", (void *)&tw_CFWriteStreamClose);
    oh2_symbol_register_override("_CFWriteStreamCopyError", (void *)&tw_CFWriteStreamCopyError);
    oh2_symbol_register_override("_CFWriteStreamOpen", (void *)&tw_CFWriteStreamOpen);
    oh2_symbol_register_override("_CFWriteStreamScheduleWithRunLoop", (void *)&tw_CFWriteStreamScheduleWithRunLoop);
    oh2_symbol_register_override("_CFWriteStreamSetClient", (void *)&tw_CFWriteStreamSetClient);
    oh2_symbol_register_override("_CFWriteStreamSetProperty", (void *)&tw_CFWriteStreamSetProperty);
    oh2_symbol_register_override("_CFWriteStreamUnscheduleFromRunLoop", (void *)&tw_CFWriteStreamUnscheduleFromRunLoop);
    oh2_symbol_register_override("___chkstk_darwin", (void *)&tw_chkstk_darwin);
    oh2_symbol_register_override("__ZdlPv", (void *)&tw_ZdlPv);
    oh2_symbol_register_override("__Znwm", (void *)&tw_Znwm);
    oh2_symbol_register_override("_objc_alloc_init", (void *)&tw_objc_alloc_init);
    oh2_symbol_register_override("___objc_personality_v0", (void *)&tw_objc_personality_v0);
    oh2_symbol_register_override("_dispatch_resume", (void *)&tw_dispatch_resume);
    oh2_symbol_register_override("_dispatch_suspend", (void *)&tw_dispatch_suspend);
    oh2_symbol_register_override("_dispatch_source_cancel", (void *)&tw_dispatch_source_cancel);
    oh2_symbol_register_override("_dispatch_source_create", (void *)&tw_dispatch_source_create);
    oh2_symbol_register_override("_dispatch_source_get_data", (void *)&tw_dispatch_source_get_data);
    oh2_symbol_register_override("_dispatch_source_set_cancel_handler", (void *)&tw_dispatch_source_set_cancel_handler);
    oh2_symbol_register_override("_dispatch_source_set_event_handler", (void *)&tw_dispatch_source_set_event_handler);
    oh2_symbol_register_override("_dispatch_source_set_timer", (void *)&tw_dispatch_source_set_timer);
}
