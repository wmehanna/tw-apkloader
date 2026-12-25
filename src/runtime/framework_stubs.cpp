/*
 * Apple services that do not exist on Android: Game Center, the App Store,
 * iCloud and motion sensors. They answer politely and do nothing.
 */

#include "oh2_runtime.h"
#include "../loader/macho_loader.h"

#include <cstring>

namespace {

struct BlockHeadStub {
    void *isa;
    int32_t flags;
    int32_t reserved;
    void (*invoke2)(void *, void *);
};

static void *g_gk_local_player   = nullptr;
static void *g_sk_payment_queue  = nullptr;
static void *g_dc_device         = nullptr;
static uint8_t  stub_ret_no(void)  { return 0; }
static void    *stub_ret_nil(void) { return nullptr; }
static void    *stub_ret_self(void *self) { return self; }
/* GameKit */
static void *gk_localPlayer(void *cls, const char *sel) {
    (void)cls; (void)sel;
    if (!g_gk_local_player) {
        g_gk_local_player = oh2_objc_alloc_instance(oh2_objc_get_class("GKLocalPlayer"), 64);
        oh2_objc_mark_immortal(g_gk_local_player);
    }
    return g_gk_local_player;
}

static void gk_reportAchievements(void *cls, const char *sel, void *achs, void *handler) {
    (void)cls; (void)sel; (void)achs;
    if (handler) {
        BlockHeadStub *b = (BlockHeadStub *)handler;
        if (b->invoke2) b->invoke2(handler, nullptr);
    }
}

static void gk_loadScores(void *self, const char *sel, void *handler) {
    (void)self; (void)sel;
    if (handler) {
        typedef void (*fn3_t)(void *, void *, void *);
        BlockHeadStub *b = (BlockHeadStub *)handler;
        if (b->invoke2) ((fn3_t)b->invoke2)(handler, nullptr, nullptr);
    }
}

/* StoreKit */
static void *sk_defaultQueue(void *cls, const char *sel) {
    (void)cls; (void)sel;
    if (!g_sk_payment_queue) {
        g_sk_payment_queue = oh2_objc_alloc_instance(oh2_objc_get_class("SKPaymentQueue"), 64);
        oh2_objc_mark_immortal(g_sk_payment_queue);
    }
    return g_sk_payment_queue;
}

static void *sk_paymentWithProduct(void *cls, const char *sel, void *prod) {
    (void)cls; (void)sel; (void)prod;
    return oh2_objc_alloc_instance(oh2_objc_get_class("SKPayment"), 64);
}

/* DeviceCheck */
static void *dc_currentDevice(void *cls, const char *sel) {
    (void)cls; (void)sel;
    if (!g_dc_device) {
        g_dc_device = oh2_objc_alloc_instance(oh2_objc_get_class("DCDevice"), 64);
        oh2_objc_mark_immortal(g_dc_device);
    }
    return g_dc_device;
}

} // namespace

extern "C" void oh2_m2_register_framework_stubs(void) {
    /* GameKit */
    oh2_objc_register_class_method("GKLocalPlayer",    "localPlayer",                            (void *)&gk_localPlayer);
    oh2_objc_register_instance_method("GKLocalPlayer", "isAuthenticated",                        (void *)&stub_ret_no);
    oh2_objc_register_instance_method("GKLocalPlayer", "setAuthenticateHandler:",                (void *)&stub_ret_nil);
    oh2_objc_register_class_method("GKAchievement",    "reportAchievements:withCompletionHandler:", (void *)&gk_reportAchievements);
    oh2_objc_register_class_method("GKAchievement",    "resetAchievementsWithCompletionHandler:", (void *)&gk_reportAchievements);
    oh2_objc_register_instance_method("GKLeaderboard", "loadScoresWithCompletionHandler:",       (void *)&gk_loadScores);

    /* StoreKit */
    oh2_objc_register_class_method("SKPaymentQueue",    "defaultQueue",              (void *)&sk_defaultQueue);
    oh2_objc_register_class_method("SKPaymentQueue",    "canMakePayments",           (void *)&stub_ret_no);
    oh2_objc_register_instance_method("SKPaymentQueue", "addTransactionObserver:",   (void *)&stub_ret_nil);
    oh2_objc_register_instance_method("SKPaymentQueue", "addPayment:",               (void *)&stub_ret_nil);
    oh2_objc_register_instance_method("SKPaymentQueue", "finishTransaction:",        (void *)&stub_ret_nil);
    oh2_objc_register_instance_method("SKPaymentQueue", "restoreCompletedTransactions", (void *)&stub_ret_nil);
    oh2_objc_register_class_method("SKPayment",         "paymentWithProduct:",       (void *)&sk_paymentWithProduct);
    oh2_objc_register_instance_method("SKProductsRequest", "initWithProductIdentifiers:", (void *)&stub_ret_self);
    oh2_objc_register_instance_method("SKProductsRequest", "start",                  (void *)&stub_ret_nil);
    oh2_objc_register_class_method("SKStoreReviewController", "requestReview",       (void *)&stub_ret_nil);

    /* CloudKit */
    oh2_objc_register_instance_method("CKRecord",    "objectForKey:",                        (void *)&stub_ret_nil);
    oh2_objc_register_instance_method("CKRecord",    "setObject:forKey:",                    (void *)&stub_ret_nil);

    /* UserNotifications */
    oh2_objc_register_instance_method("UNUserNotificationCenter", "setDelegate:",              (void *)&stub_ret_nil);

    /* DeviceCheck */
    oh2_objc_register_class_method("DCDevice",    "currentDevice",                  (void *)&dc_currentDevice);

    /* AVPlayer */
    oh2_objc_register_instance_method("AVPlayer",    "play",                             (void *)&stub_ret_nil);
    oh2_objc_register_instance_method("AVPlayer",    "pause",                            (void *)&stub_ret_nil);
    oh2_objc_register_instance_method("AVPlayer",    "setRate:",                         (void *)&stub_ret_nil);
    oh2_objc_register_instance_method("AVPlayer",    "setVolume:",                       (void *)&stub_ret_nil);

    /* CMMotionManager */
    oh2_objc_register_instance_method("CMMotionManager", "setDeviceMotionUpdateInterval:", (void *)&stub_ret_nil);
    oh2_objc_register_instance_method("CMMotionManager", "startDeviceMotionUpdates",       (void *)&stub_ret_nil);
    oh2_objc_register_instance_method("CMMotionManager", "deviceMotion",                   (void *)&stub_ret_nil);
}
