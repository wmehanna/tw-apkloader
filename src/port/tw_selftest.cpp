/*
 * On-device checks of the Foundation bridge. The app runs them at start when
 * the file "selftest" exists in its files directory. CONTRIBUTING.md has the commands.
 */
#include "macho_loader.h"
#include "tw_platform.h"

#include <android/log.h>
#include <cmath>
#include <cstring>
#include <string>
#include <unistd.h>

extern "C" void oh2_objc_msgSend(void);

namespace {
int g_failed = 0, g_passed = 0;

template <typename R = void *, typename... A>
R msg(void *o, const char *sel, A... a) { return ((R (*)(void *, const char *, A...))oh2_objc_msgSend)(o, oh2_objc_intern_selector(sel), a...); }
void *cls(const char *n) { return oh2_objc_get_class(n); }
void *S(const char *s) { return oh2_rt_autorelease_add(oh2_objc_create_string(s)); }
std::string str(void *o) { char b[2048]; const char *s = o ? darwin_cfstring_utf8(o, b, sizeof(b)) : nullptr; return s ? s : "(nil)"; }

void check(bool ok, const char *what, const std::string &got = "") {
    ok ? ++g_passed : ++g_failed;
    if (!ok) __android_log_print(ANDROID_LOG_ERROR, "TW_TEST", "FAIL %s %s", what, got.c_str());
}
void eq(const std::string &got, const char *want, const char *what) { check(got == want, what, "got '" + got + "'"); }
void eq(double got, double want, const char *what) { check(fabs(got - want) < 1e-9, what, "got " + std::to_string(got)); }
int count(void *a) { return (int)msg<uint64_t>(a, "count"); }
void *at(void *a, uint64_t i) { return msg(a, "objectAtIndex:", i); }
} // namespace

extern "C" void tw_selftest(void) {
    void *pool = oh2_rt_autorelease_push();

    void *lines = msg(S("char id=65 x=5 y=6\nkerning a=1"), "componentsSeparatedByString:", S("\n"));
    eq(count(lines), 2, "split lines");
    void *copy = msg(msg(cls("NSMutableArray"), "alloc"), "initWithArray:", lines);
    eq(count(copy), 2, "mutable initWithArray:");
    copy = msg(msg(cls("NSArray"), "alloc"), "initWithArray:", lines);
    eq(count(copy), 2, "initWithArray:");
    void *e = msg(msg(at(lines, 0), "componentsSeparatedByString:", S("=")), "objectEnumerator");
    msg(e, "nextObject");
    eq(msg<int>(msg(e, "nextObject"), "intValue"), 65, "enumerator intValue");
    eq(msg<int>(msg(e, "nextObject"), "intValue"), 5, "enumerator second intValue");
    check(msg<uint8_t>(at(lines, 0), "hasPrefix:", S("char")), "hasPrefix:");
    check(!msg<uint8_t>(at(lines, 0), "hasPrefix:", S("common")), "hasPrefix: mismatch");
    void *font = msg(cls("NSString"), "stringWithContentsOfFile:encoding:error:",
                     msg(msg(cls("NSBundle"), "mainBundle"), "pathForResource:ofType:", S("font3@4x"), S("fnt")), (uint64_t)4, (void *)nullptr);
    check(count(msg(font, "componentsSeparatedByString:", S("\n"))) > 100, "font file lines", str(font).substr(0, 60));

    void *umlaut = S("Fl\xc3\xbcgel \xe2\x82\xac");
    eq(msg<uint64_t>(umlaut, "length"), 8, "UTF-16 length");
    eq(msg<uint16_t>(umlaut, "characterAtIndex:", (uint64_t)2), 0xfc, "characterAtIndex:");
    eq(str(msg(umlaut, "substringToIndex:", (uint64_t)3)), "Fl\xc3\xbc", "substringToIndex:");
    check(msg<int64_t>(S("4.1"), "compare:options:", S("16.0"), (uint64_t)64) < 0, "numeric version compare");
    eq(str(msg(S("a, b"), "stringByAppendingString:", S("c"))), "a, bc", "stringByAppendingString:");

    /* A save file must come back exactly. */
    void *save = msg(msg(cls("NSMutableDictionary"), "alloc"), "init");
    auto put = [&](const char *k, void *v) { msg<void>(save, "setObject:forKey:", v, S(k)); };
    put("int", msg(cls("NSNumber"), "numberWithInt:", -7));
    put("float", msg(cls("NSNumber"), "numberWithFloat:", 0.1f));
    put("bool", msg(cls("NSNumber"), "numberWithBool:", (uint8_t)1));
    put("text <&>", S("J\xc3\xbcrgen <\"&\">"));
    put("date", msg(cls("NSDate"), "dateWithTimeIntervalSince1970:", 1700000000.0));
    put("list", lines);
    put("data", oh2_rt_autorelease_add(oh2_objc_data_create("\0\1\2\xff", 4)));
    void *path = msg(S(oh2_objc_get_bundle_root()), "stringByAppendingString:", S("/Documents/selftest.plist"));
    check(msg<uint8_t>(save, "writeToFile:atomically:", path, (uint8_t)1), "writeToFile:");
    void *back = msg(cls("NSDictionary"), "dictionaryWithContentsOfFile:", path);
    auto get = [&](const char *k) { return msg(back, "objectForKey:", S(k)); };
    eq(count(back), 7, "saved keys");
    eq(msg<int>(get("int"), "intValue"), -7, "saved int");
    check(msg<float>(get("float"), "floatValue") == 0.1f, "saved float");
    check(msg<uint8_t>(get("bool"), "boolValue"), "saved bool");
    eq(str(get("text <&>")), "J\xc3\xbcrgen <\"&\">", "saved text");
    eq(msg<double>(get("date"), "timeIntervalSince1970"), 1700000000.0, "saved date");
    eq(count(get("list")), 2, "saved array");
    eq(msg<uint64_t>(get("data"), "length"), 4, "saved data");
    unlink(str(path).c_str());

    void *archived = msg(cls("NSKeyedArchiver"), "archivedDataWithRootObject:", save);
    eq(count(msg(cls("NSKeyedUnarchiver"), "unarchiveObjectWithData:", archived)), 7, "archive copy");
    eq(str(msg(cls("NSString"), "stringWithString:", msg(get("date"), "description"))), "2023-11-14 22:13:20 +0000", "date description");
    double pt[2] = {3.5, -2};
    void *value = msg(cls("NSValue"), "valueWithBytes:objCType:", (const void *)pt, "{CGPoint=dd}");
    double out[2] = {0, 0};
    msg<void>(value, "getValue:", (void *)out);
    check(out[0] == 3.5 && out[1] == -2, "NSValue round trip");

    void *item = msg(cls("NSObject"), "alloc");
    void *arr = msg(msg(cls("NSMutableArray"), "alloc"), "init");
    msg<void>(arr, "addObject:", item);
    eq(oh2_objc_get_refcount(item), 2, "array retains");
    oh2_objc_release_object(arr);
    eq(oh2_objc_get_refcount(item), 1, "array releases on dealloc");
    check(oh2_objc_responds(item, oh2_objc_intern_selector("hash")), "responds: yes");
    check(!oh2_objc_responds(item, oh2_objc_intern_selector("noSuchThing")), "responds: no");
    void *weak = nullptr;
    oh2_objc_weak_store(&weak, item, 0);
    oh2_objc_release_object(item);
    check(weak == nullptr, "weak reference cleared");

    oh2_rt_autorelease_pop(pool);
    __android_log_print(g_failed ? ANDROID_LOG_ERROR : ANDROID_LOG_INFO, "TW_TEST", "%d passed, %d failed", g_passed, g_failed);
}
