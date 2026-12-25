/*
 * Foundation behaviour Tiny Wings depends on: property lists, archives,
 * persistent defaults, collections, dates, text and localisation.
 *
 * Ownership follows Cocoa: init/copy return +1, everything else autoreleased.
 */
#include "macho_loader.h"
#include "ns_payload.h"

#include <android/log.h>
#include <arpa/inet.h>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <map>
#include <mutex>
#include <netdb.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>
#include <utility>
#include <vector>

extern "C" {
void oh2_objc_msgSend(void);
void *oh2_rt_autorelease_add(void *obj);
int oh2_libc_wrapper_translate_path(const char *darwin_path, char *out_buf, size_t out_sz);
std::vector<void *> *oh2_objc_array_storage(void *obj, bool create);
std::unordered_map<std::string, void *> *oh2_objc_dict_storage(void *obj, bool create);
void oh2_set_describe_hook(bool (*hook)(const void *obj, char *out, size_t size));
void darwin_objc_dictWithObjectsAndKeys(void);
void darwin_objc_stringByAppendingFormat(void);
void *darwin_objc_stringWithFormat_impl(void *self, const char *sel, const void *fmt, char *sp);
}

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "TW_NS", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "TW_NS", __VA_ARGS__)

namespace {

constexpr double kEpoch2001 = 978307200.0;

template <typename R = void *, typename... A>
R msg(void *obj, const char *sel, A... args) {
    return ((R (*)(void *, const char *, A...))oh2_objc_msgSend)(obj, sel, args...);
}
void *retain(void *o) { return oh2_objc_retain_object(o); }
void release(void *o) { oh2_objc_release_object(o); }
void *autoreleased(void *o) { return oh2_rt_autorelease_add(o); }

NSOpaquePayload *payload(void *o) { return (NSOpaquePayload *)o; }

std::string str(const void *o) {
    if (!o) return "";
    char scratch[1024];
    const char *s = darwin_cfstring_utf8(o, scratch, sizeof(scratch));
    return s ? s : "";
}
void *new_str(const std::string &s) { return oh2_objc_create_string_len(s.data(), s.size()); }
void *ns(const std::string &s) { return autoreleased(new_str(s)); }

bool is_kind(void *o, const char *cls) {
    void *c = oh2_objc_get_class(cls);
    for (void *k = o ? *(void **)o : nullptr; k; k = ((void **)k)[1]) if (k == c) return true;
    return false;
}

void *new_object(const char *cls) {
    return oh2_objc_alloc_instance(oh2_objc_get_class(cls), sizeof(NSOpaquePayload));
}
void *new_number(int64_t i, double d, int kind) {
    void *o = new_object("NSNumber");
    payload(o)->num_i64 = i;
    payload(o)->num_f64 = d;
    payload(o)->stack_size = (size_t)kind;
    return o;
}
void *new_real(double d) {
    return new_number(std::isfinite(d) ? (int64_t)d : 0, d, NS_NUMBER_REAL);
}
void *new_date(double since2001) {
    void *o = new_object("NSDate");
    /* The date bridge reads an exact 0.0 as "now". */
    payload(o)->date_ref = since2001 == 0.0 ? 1e-9 : since2001;
    return o;
}
void *new_array() { return oh2_objc_array_create(nullptr, 0); }
void array_push_owned(void *arr, void *item) {
    if (!item) return;
    oh2_objc_array_add(arr, item);
    release(item);
}

std::string number_text(void *o) {
    char b[64];
    NSOpaquePayload *p = payload(o);
    if (p->stack_size == NS_NUMBER_REAL) snprintf(b, sizeof(b), "%.17g", p->num_f64);
    else snprintf(b, sizeof(b), "%lld", (long long)p->num_i64);
    return b;
}
bool describe(const void *obj, char *out, size_t size) {
    void *o = const_cast<void *>(obj);
    if (is_kind(o, "NSDate")) {
        time_t t = (time_t)floor(payload(o)->date_ref + kEpoch2001);
        struct tm tm;
        gmtime_r(&t, &tm);
        strftime(out, size, "%Y-%m-%d %H:%M:%S +0000", &tm);
        return true;
    }
    if (!is_kind(o, "NSNumber")) return false;
    if (payload(o)->stack_size == NS_NUMBER_REAL) snprintf(out, size, "%g", payload(o)->num_f64);
    else snprintf(out, size, "%lld", (long long)payload(o)->num_i64);
    return true;
}

/* ---------------------------------------------------------------- files */

std::string real_path(const std::string &p) {
    char out[1024];
    if (oh2_libc_wrapper_translate_path(p.c_str(), out, sizeof(out)) < 0) return p;
    return out;
}
std::string bundle(const std::string &rel) { return std::string(oh2_objc_get_bundle_root()) + "/" + rel; }

bool read_file(const std::string &path, std::string &out) {
    FILE *f = path.empty() ? nullptr : fopen(real_path(path).c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    bool ok = !ferror(f);
    fclose(f);
    return ok;
}

/* Always atomic, so a process killed mid-save keeps the previous file. */
bool write_file(const std::string &path, const std::string &data) {
    if (path.empty()) return false;
    std::string dst = real_path(path), tmp = dst + ".tmp";
    for (size_t i = dst.find('/', 1); i != std::string::npos; i = dst.find('/', i + 1)) {
        mkdir(dst.substr(0, i).c_str(), 0700);
    }
    FILE *f = fopen(tmp.c_str(), "wb");
    if (!f) { LOGE("cannot write %s: %s", tmp.c_str(), strerror(errno)); return false; }
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size() && fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok = (fclose(f) == 0) && ok;
    if (ok) ok = rename(tmp.c_str(), dst.c_str()) == 0;
    if (!ok) { LOGE("saving %s failed: %s", dst.c_str(), strerror(errno)); unlink(tmp.c_str()); }
    return ok;
}

/* ---------------------------------------------------------------- text */

void utf8_append(std::string &out, uint32_t c) {
    if (c < 0x80) out += (char)c;
    else if (c < 0x800) { out += (char)(0xC0 | c >> 6); out += (char)(0x80 | (c & 63)); }
    else if (c < 0x10000) {
        out += (char)(0xE0 | c >> 12); out += (char)(0x80 | (c >> 6 & 63)); out += (char)(0x80 | (c & 63));
    } else {
        out += (char)(0xF0 | c >> 18); out += (char)(0x80 | (c >> 12 & 63));
        out += (char)(0x80 | (c >> 6 & 63)); out += (char)(0x80 | (c & 63));
    }
}
/* Decodes one code point at *p and advances; malformed bytes pass through. */
uint32_t utf8_next(const char *&p) {
    uint8_t c = (uint8_t)*p++;
    int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (!extra) return c;
    uint32_t v = c & (0x3F >> extra);
    while (extra-- > 0 && ((uint8_t)*p & 0xC0) == 0x80) v = v << 6 | ((uint8_t)*p++ & 0x3F);
    return v;
}
std::u16string utf16(const std::string &s) {
    std::u16string out;
    for (const char *p = s.c_str(), *e = p + s.size(); p < e;) {
        uint32_t c = utf8_next(p);
        if (c >= 0x10000) { c -= 0x10000; out += (char16_t)(0xD800 + (c >> 10)); out += (char16_t)(0xDC00 + (c & 0x3FF)); }
        else out += (char16_t)c;
    }
    return out;
}
std::string utf8(const std::u16string &s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        uint32_t c = s[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < s.size()) c = 0x10000 + ((c - 0xD800) << 10) + (s[++i] - 0xDC00);
        utf8_append(out, c);
    }
    return out;
}

/* ---------------------------------------------------------------- property lists */

class BinaryPlist {
public:
    explicit BinaryPlist(const std::string &d) : d_(d) {}
    void *parse() {
        if (d_.size() < 40) return nullptr;
        size_t t = d_.size() - 32;
        offSize_ = byte(t + 6); refSize_ = byte(t + 7);
        count_ = be(t + 8, 8);
        uint64_t top = be(t + 16, 8);
        table_ = be(t + 24, 8);
        if (!offSize_ || offSize_ > 8 || !refSize_ || refSize_ > 8 || count_ > d_.size() ||
            table_ > t || count_ * offSize_ > t - table_) return nullptr;
        return object(top, 0);
    }
private:
    const std::string &d_;
    uint64_t offSize_ = 0, refSize_ = 0, count_ = 0, table_ = 0;

    uint8_t byte(size_t i) const { return i < d_.size() ? (uint8_t)d_[i] : 0; }
    uint64_t be(size_t i, size_t n) const {
        uint64_t v = 0;
        while (n--) v = v << 8 | byte(i++);
        return v;
    }
    /* Returns a +1 object. */
    void *object(uint64_t ref, int depth) {
        if (ref >= count_ || depth > 64) return nullptr;
        size_t p = (size_t)be((size_t)(table_ + ref * offSize_), offSize_);
        uint8_t tag = byte(p++), hi = tag >> 4, lo = tag & 15;
        uint64_t n = lo;
        if (hi >= 4 && lo == 15) {
            size_t s = (size_t)1 << (byte(p++) & 3);
            n = be(p, s);
            p += s;
        }
        if (hi >= 4 && n > d_.size()) return nullptr;
        switch (hi) {
            case 0: return tag == 8 || tag == 9 ? new_number(tag == 9, tag == 9, NS_NUMBER_BOOL) : nullptr;
            case 1: {
                size_t s = (size_t)1 << (lo & 7);
                int64_t v = (int64_t)(s > 8 ? be(p + s - 8, 8) : be(p, s));
                return new_number(v, (double)v, NS_NUMBER_INTEGER);
            }
            case 2: {
                if (lo == 2) { uint32_t b = (uint32_t)be(p, 4); float f; memcpy(&f, &b, 4); return new_real(f); }
                uint64_t b = be(p, 8); double f; memcpy(&f, &b, 8); return new_real(f);
            }
            case 3: { uint64_t b = be(p, 8); double f; memcpy(&f, &b, 8); return new_date(f); }
            case 4: return p + n <= d_.size() ? oh2_objc_data_create(d_.data() + p, (size_t)n) : nullptr;
            case 5: return p + n <= d_.size() ? oh2_objc_create_string_len(d_.data() + p, (size_t)n) : nullptr;
            case 6: {
                std::u16string u;
                for (uint64_t i = 0; i < n; ++i) u += (char16_t)be(p + i * 2, 2);
                return new_str(utf8(u));
            }
            case 10: case 12: {
                void *a = new_array();
                for (uint64_t i = 0; i < n; ++i) array_push_owned(a, object(be(p + i * refSize_, refSize_), depth + 1));
                return a;
            }
            case 13: {
                void *m = oh2_objc_dict_create();
                for (uint64_t i = 0; i < n; ++i) {
                    void *k = object(be(p + i * refSize_, refSize_), depth + 1);
                    void *v = object(be(p + (n + i) * refSize_, refSize_), depth + 1);
                    if (k && v) oh2_objc_dict_set(m, str(k).c_str(), v);
                    release(k); release(v);
                }
                return m;
            }
        }
        return nullptr;
    }
};

const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

class XmlPlist {
public:
    explicit XmlPlist(const std::string &d) : d_(d) {}
    void *parse() {
        std::string tag;
        while (next(tag)) {
            if (tag.empty() || tag[0] == '?' || tag[0] == '!' || tag == "plist") continue;
            return value(tag, 0);
        }
        return nullptr;
    }
private:
    const std::string &d_;
    size_t p_ = 0;
    bool selfClosed_ = false;

    bool next(std::string &tag) {
        for (;;) {
            size_t a = d_.find('<', p_);
            if (a == std::string::npos) return false;
            if (d_.compare(a, 4, "<!--") == 0) {
                size_t e = d_.find("-->", a);
                if (e == std::string::npos) return false;
                p_ = e + 3;
                continue;
            }
            size_t b = d_.find('>', a);
            if (b == std::string::npos) return false;
            selfClosed_ = d_[b - 1] == '/';
            tag = d_.substr(a + 1, b - a - 1 - (selfClosed_ ? 1 : 0));
            size_t sp = tag.find_first_of(" \t\r\n");
            if (sp != std::string::npos) tag.resize(sp);
            p_ = b + 1;
            return true;
        }
    }
    std::string text() {
        if (selfClosed_) return "";
        size_t e = d_.find('<', p_);
        if (e == std::string::npos) e = d_.size();
        std::string raw = d_.substr(p_, e - p_), out;
        size_t close = d_.find('>', e);
        p_ = close == std::string::npos ? d_.size() : close + 1;
        for (size_t i = 0; i < raw.size(); ++i) {
            size_t semi;
            if (raw[i] != '&' || (semi = raw.find(';', i)) == std::string::npos) { out += raw[i]; continue; }
            std::string e2 = raw.substr(i + 1, semi - i - 1);
            if (e2 == "lt") out += '<';
            else if (e2 == "gt") out += '>';
            else if (e2 == "amp") out += '&';
            else if (e2 == "quot") out += '"';
            else if (e2 == "apos") out += '\'';
            else if (e2[0] == '#') utf8_append(out, (uint32_t)(e2[1] == 'x' ? strtoul(e2.c_str() + 2, nullptr, 16)
                                                                           : strtoul(e2.c_str() + 1, nullptr, 10)));
            i = semi;
        }
        return out;
    }
    void *value(const std::string &tag, int depth) {
        if (tag == "string") return new_str(text());
        if (tag == "integer") { int64_t v = strtoll(text().c_str(), nullptr, 0); return new_number(v, (double)v, NS_NUMBER_INTEGER); }
        if (tag == "real") return new_real(strtod(text().c_str(), nullptr));
        if (tag == "true" || tag == "false") {
            bool v = tag == "true";
            if (!selfClosed_) text();
            return new_number(v, v, NS_NUMBER_BOOL);
        }
        if (tag == "date") {
            struct tm tm = {};
            strptime(text().c_str(), "%Y-%m-%dT%H:%M:%SZ", &tm);
            return new_date((double)timegm(&tm) - kEpoch2001);
        }
        if (tag == "data") {
            std::string out;
            uint32_t acc = 0; int bits = 0;
            for (char c : text()) {
                const char *q = c ? strchr(kB64, c) : nullptr;
                if (!q) continue;
                acc = acc << 6 | (uint32_t)(q - kB64);
                if ((bits += 6) >= 8) out += (char)(acc >> (bits -= 8));
            }
            return oh2_objc_data_create(out.data(), out.size());
        }
        if (depth > 64) return nullptr;
        std::string t;
        if (tag == "array") {
            void *a = new_array();
            if (!selfClosed_) while (next(t) && t != "/array") array_push_owned(a, value(t, depth + 1));
            return a;
        }
        if (tag == "dict") {
            void *m = oh2_objc_dict_create();
            if (!selfClosed_) while (next(t) && t != "/dict") {
                if (t != "key") continue;
                std::string k = text();
                if (!next(t)) break;
                void *v = value(t, depth + 1);
                if (v) oh2_objc_dict_set(m, k.c_str(), v);
                release(v);
            }
            return m;
        }
        return nullptr;
    }
};

/* .strings source form:  "key" = "value"; */
void *parse_strings(const std::string &d) {
    void *m = oh2_objc_dict_create();
    std::vector<std::string> pair;
    for (size_t i = 0; i < d.size(); ++i) {
        if (d.compare(i, 2, "/*") == 0) { i = d.find("*/", i); if (i == std::string::npos) break; ++i; continue; }
        if (d.compare(i, 2, "//") == 0) { i = d.find('\n', i); if (i == std::string::npos) break; continue; }
        if (d[i] != '"') continue;
        std::string s;
        for (++i; i < d.size() && d[i] != '"'; ++i) {
            if (d[i] == '\\' && i + 1 < d.size()) { ++i; s += d[i] == 'n' ? '\n' : d[i] == 't' ? '\t' : d[i]; }
            else s += d[i];
        }
        pair.push_back(s);
        if (pair.size() == 2) {
            void *v = new_str(pair[1]);
            oh2_objc_dict_set(m, pair[0].c_str(), v);
            release(v);
            pair.clear();
        }
    }
    return m;
}

void *parse_plist(const std::string &d) {
    if (d.compare(0, 8, "bplist00") == 0) return BinaryPlist(d).parse();
    if (d.find("<plist") != std::string::npos) return XmlPlist(d).parse();
    return nullptr;
}

void xml_text(std::string &out, const std::string &s) {
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else out += c;
    }
}

std::string data_bytes(void *o) {
    const char *b = msg<const char *>(o, "bytes");
    uint64_t n = msg<uint64_t>(o, "length");
    return b && n ? std::string(b, (size_t)n) : std::string();
}

/* Returns false when the graph holds something a property list cannot. */
bool write_value(std::string &out, void *o, int depth = 0) {
    if (!o || depth > 64) return false;
    if (is_kind(o, "NSDictionary")) {
        out += "<dict>";
        auto *m = oh2_objc_dict_storage(o, false);
        if (m) for (const auto &kv : std::map<std::string, void *>(m->begin(), m->end())) {
            out += "<key>"; xml_text(out, kv.first); out += "</key>";
            if (!write_value(out, kv.second, depth + 1)) return false;
        }
        out += "</dict>\n";
    } else if (is_kind(o, "NSArray")) {
        out += "<array>";
        auto *v = oh2_objc_array_storage(o, false);
        if (v) for (void *it : *v) if (!write_value(out, it, depth + 1)) return false;
        out += "</array>\n";
    } else if (is_kind(o, "NSNumber")) {
        size_t k = payload(o)->stack_size;
        if (k == NS_NUMBER_BOOL) out += payload(o)->num_i64 ? "<true/>" : "<false/>";
        else if (k == NS_NUMBER_REAL) out += "<real>" + number_text(o) + "</real>";
        else out += "<integer>" + number_text(o) + "</integer>";
    } else if (is_kind(o, "NSDate")) {
        time_t t = (time_t)floor(payload(o)->date_ref + kEpoch2001);
        struct tm tm; char b[40];
        gmtime_r(&t, &tm);
        strftime(b, sizeof(b), "%Y-%m-%dT%H:%M:%SZ", &tm);
        out += std::string("<date>") + b + "</date>";
    } else if (is_kind(o, "NSData")) {
        std::string d = data_bytes(o);
        out += "<data>";
        for (size_t i = 0; i < d.size(); i += 3) {
            uint32_t v = (uint32_t)(uint8_t)d[i] << 16;
            if (i + 1 < d.size()) v |= (uint32_t)(uint8_t)d[i + 1] << 8;
            if (i + 2 < d.size()) v |= (uint8_t)d[i + 2];
            out += kB64[v >> 18]; out += kB64[v >> 12 & 63];
            out += i + 1 < d.size() ? kB64[v >> 6 & 63] : '=';
            out += i + 2 < d.size() ? kB64[v & 63] : '=';
        }
        out += "</data>";
    } else if (is_kind(o, "NSString")) {
        out += "<string>"; xml_text(out, str(o)); out += "</string>";
    } else {
        LOGE("cannot store a %s in a property list", oh2_objc_object_class_name(o));
        return false;
    }
    return true;
}
bool plist_text(void *o, std::string &out) {
    out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\">\n";
    if (!write_value(out, o)) return false;
    out += "</plist>\n";
    return true;
}
void *load_plist(void *path, const char *cls) {
    std::string d;
    if (!read_file(str(path), d)) return nullptr;
    void *o = parse_plist(d);
    if (o && !is_kind(o, cls)) { release(o); o = nullptr; }
    return o;
}
uint8_t plist_writeToFile(void *self, const char *, void *path, uint8_t) {
    std::string out;
    return plist_text(self, out) && write_file(str(path), out);
}
void *plist_withData(void *, const char *, void *data, uint64_t, void *, void **err) {
    if (err) *err = nullptr;
    return data ? autoreleased(parse_plist(data_bytes(data))) : nullptr;
}
void *plist_toData(void *, const char *, void *obj, uint64_t, uint64_t, void **err) {
    if (err) *err = nullptr;
    std::string out;
    return plist_text(obj, out) ? autoreleased(oh2_objc_data_create(out.data(), out.size())) : nullptr;
}
void *dict_withFile(void *, const char *, void *path) { return autoreleased(load_plist(path, "NSDictionary")); }
void *dict_initWithFile(void *self, const char *, void *path) { release(self); return load_plist(path, "NSDictionary"); }
void *arr_withFile(void *, const char *, void *path) { return autoreleased(load_plist(path, "NSArray")); }
void *arr_initWithFile(void *self, const char *, void *path) { release(self); return load_plist(path, "NSArray"); }
uint8_t data_writeToFile(void *self, const char *, void *path, uint8_t) { return write_file(str(path), data_bytes(self)); }
uint8_t str_writeToFile(void *self, const char *, void *path, uint8_t, uint64_t, void **err) {
    if (err) *err = nullptr;
    return write_file(str(path), str(self));
}

/* ---------------------------------------------------------------- archives: containers of plain values */

void *archive_data(void *cls, const char *sel, void *root) { return plist_toData(cls, sel, root, 0, 0, nullptr); }
void *archive_data_secure(void *cls, const char *sel, void *root, uint8_t, void **err) {
    return plist_toData(cls, sel, root, 0, 0, err);
}
uint8_t archive_toFile(void *, const char *sel, void *root, void *path) { return plist_writeToFile(root, sel, path, 1); }
void *unarchive_file(void *, const char *, void *path) {
    std::string d;
    return read_file(str(path), d) ? autoreleased(parse_plist(d)) : nullptr;
}
void *unarchive_data(void *cls, const char *sel, void *data) { return plist_withData(cls, sel, data, 0, nullptr, nullptr); }

/* ---------------------------------------------------------------- NSUserDefaults */

std::recursive_mutex g_defaults_mutex;
void *g_defaults = nullptr;   /* NSMutableDictionary */
bool g_defaults_dirty = false;

std::string defaults_path() { return bundle("Library/Preferences/defaults.plist"); }
void *defaults() {
    if (!g_defaults) {
        std::string d;
        if (read_file(defaults_path(), d)) g_defaults = parse_plist(d);
        if (g_defaults && !is_kind(g_defaults, "NSDictionary")) { release(g_defaults); g_defaults = nullptr; }
        if (!g_defaults) g_defaults = oh2_objc_dict_create();
    }
    return g_defaults;
}
void *ud_object(void *, const char *, void *key) {
    std::lock_guard<std::recursive_mutex> lk(g_defaults_mutex);
    return autoreleased(retain(oh2_objc_dict_get(defaults(), str(key).c_str())));
}
void ud_set(void *, const char *, void *val, void *key) {
    std::lock_guard<std::recursive_mutex> lk(g_defaults_mutex);
    msg<void>(defaults(), "setObject:forKey:", val, key);
    g_defaults_dirty = true;
}
void ud_remove(void *s, const char *c, void *key) { ud_set(s, c, nullptr, key); }
void ud_setOwned(void *val, void *key) { ud_set(nullptr, nullptr, val, key); release(val); }
void ud_setInteger(void *, const char *, int64_t v, void *key) { ud_setOwned(new_number(v, (double)v, NS_NUMBER_INTEGER), key); }
void ud_setBool(void *, const char *, uint8_t v, void *key) { ud_setOwned(new_number(v != 0, v != 0, NS_NUMBER_BOOL), key); }
void ud_setFloat(void *, const char *, float v, void *key) { ud_setOwned(new_real(v), key); }
void ud_setDouble(void *, const char *, double v, void *key) { ud_setOwned(new_real(v), key); }
int64_t ud_integer(void *s, const char *c, void *key) { return msg<int64_t>(ud_object(s, c, key), "integerValue"); }
float ud_float(void *s, const char *c, void *key) { return msg<float>(ud_object(s, c, key), "floatValue"); }
double ud_double(void *s, const char *c, void *key) { return msg<double>(ud_object(s, c, key), "doubleValue"); }
uint8_t ud_bool(void *s, const char *c, void *key) { return msg<uint8_t>(ud_object(s, c, key), "boolValue"); }
void *ud_typed(void *s, const char *c, void *key, const char *cls) {
    void *v = ud_object(s, c, key);
    return is_kind(v, cls) ? v : nullptr;
}
void *ud_array(void *s, const char *c, void *key) { return ud_typed(s, c, key, "NSArray"); }
void *ud_dict(void *s, const char *c, void *key) { return ud_typed(s, c, key, "NSDictionary"); }
uint8_t ud_sync(void *, const char *) {
    std::lock_guard<std::recursive_mutex> lk(g_defaults_mutex);
    if (!g_defaults_dirty) return 1;
    std::string out;
    if (!plist_text(defaults(), out) || !write_file(defaults_path(), out)) return 0;
    g_defaults_dirty = false;
    return 1;
}

/* ---------------------------------------------------------------- NSNumber, NSValue */

void *num_bool(void *, const char *, uint8_t v) { return autoreleased(new_number(v != 0, v != 0, NS_NUMBER_BOOL)); }
void *num_double(void *, const char *, double v) { return autoreleased(new_real(v)); }
void *num_float(void *, const char *, float v) { return autoreleased(new_real(v)); }
void *num_char(void *, const char *, int8_t v) { return autoreleased(new_number(v, v, NS_NUMBER_INTEGER)); }
uint8_t num_boolValue(void *s, const char *) { return payload(s)->num_f64 != 0.0 || payload(s)->num_i64 != 0; }
uint8_t num_isEqual(void *s, const char *, void *o) {
    if (s == o) return 1;
    return is_kind(o, "NSNumber") && payload(s)->num_f64 == payload(o)->num_f64 && payload(s)->num_i64 == payload(o)->num_i64;
}
int64_t num_compare(void *s, const char *, void *o) {
    double a = payload(s)->num_f64, b = o ? payload(o)->num_f64 : 0;
    return a < b ? -1 : a > b;
}
void *num_string(void *s, const char *) { char b[64]; describe(s, b, sizeof(b)); return ns(b); }

struct ValueObject { void *isa; void *reserved; size_t size; alignas(16) uint8_t bytes[128]; };
struct Pt { double x, y; };
struct Rc { double x, y, w, h; };

/* Size of one ObjC type encoding; advances *p past it. */
size_t type_size(const char *&p, size_t &align) {
    while (*p && strchr("rnNoORV", *p)) ++p;
    char c = *p ? *p++ : 0;
    switch (c) {
        case 'c': case 'C': case 'B': align = 1; return 1;
        case 's': case 'S': align = 2; return 2;
        case 'i': case 'I': case 'l': case 'L': case 'f': align = 4; return 4;
        case '^': { size_t a; type_size(p, a); align = 8; return 8; }
        case '[': {
            size_t n = strtoul(p, const_cast<char **>(&p), 10), s = type_size(p, align);
            if (*p == ']') ++p;
            return n * s;
        }
        case '{': case '(': {
            char end = c == '{' ? '}' : ')';
            while (*p && *p != '=' && *p != end) ++p;
            if (*p == '=') ++p;
            size_t total = 0; align = 1;
            while (*p && *p != end) {
                if (*p == '"') { p = strchr(p + 1, '"'); if (!p) { p = ""; break; } ++p; }
                size_t a = 1, s = type_size(p, a);
                if (a > align) align = a;
                if (c == '{') total = (total + a - 1) / a * a + s;
                else if (s > total) total = s;
            }
            if (*p) ++p;
            return (total + align - 1) / align * align;
        }
        default: align = 8; return 8;
    }
}
void *value_make(const void *bytes, size_t n) {
    ValueObject *v = (ValueObject *)oh2_objc_alloc_instance(oh2_objc_get_class("NSValue"), sizeof(ValueObject));
    v->size = std::min(n, sizeof(v->bytes));
    if (bytes) memcpy(v->bytes, bytes, v->size);
    return autoreleased(v);
}
void *value_withBytes(void *, const char *, const void *bytes, const char *type) {
    size_t a, n = type_size(type, a);
    if (n > sizeof(ValueObject::bytes)) LOGE("NSValue payload of %zu bytes truncated", n);
    return value_make(bytes, n);
}
void value_get(void *s, const char *, void *out) { memcpy(out, ((ValueObject *)s)->bytes, ((ValueObject *)s)->size); }
void *value_withPoint(void *, const char *, Pt p) { return value_make(&p, sizeof(p)); }
void *value_withRect(void *, const char *, Rc r) { return value_make(&r, sizeof(r)); }
Pt value_point(void *s, const char *) { return *(Pt *)((ValueObject *)s)->bytes; }
Rc value_rect(void *s, const char *) { return *(Rc *)((ValueObject *)s)->bytes; }

/* ---------------------------------------------------------------- NSString */

uint64_t str_length(void *s, const char *) {
    char scratch[1024];
    const char *p = darwin_cfstring_utf8(s, scratch, sizeof(scratch));
    uint64_t n = 0;
    for (; p && *p; ++p) {
        uint8_t c = (uint8_t)*p;
        n += c >= 0xF0 ? 2 : (c & 0xC0) != 0x80;
    }
    return n;
}
uint16_t str_charAt(void *s, const char *, uint64_t i) {
    char scratch[1024];
    const char *p = darwin_cfstring_utf8(s, scratch, sizeof(scratch));
    while (p && *p) {
        uint32_t c = utf8_next(p);
        if (c >= 0x10000) {
            c -= 0x10000;
            if (i == 0) return (uint16_t)(0xD800 + (c >> 10));
            if (i == 1) return (uint16_t)(0xDC00 + (c & 0x3FF));
            i -= 2;
        } else if (i-- == 0) return (uint16_t)c;
    }
    return 0;
}
void *str_to(void *s, const char *, uint64_t i) { std::u16string u = utf16(str(s)); return ns(utf8(u.substr(0, (size_t)i))); }
void *str_from(void *s, const char *, uint64_t i) {
    std::u16string u = utf16(str(s));
    return ns(i < u.size() ? utf8(u.substr((size_t)i)) : "");
}
struct Range { uint64_t location, length; };
void *str_range(void *s, const char *, Range r) {
    std::u16string u = utf16(str(s));
    return ns(r.location < u.size() ? utf8(u.substr((size_t)r.location, (size_t)r.length)) : "");
}
uint8_t str_contains(void *s, const char *, void *o) { return str(s).find(str(o)) != std::string::npos; }
uint8_t str_isEqual(void *s, const char *, void *o) {
    return s == o || (o && is_kind(o, "NSString") && str(s) == str(o));
}
/* Numeric option (64) matters for version strings such as "10.0" and "4.1". */
int64_t str_compareOptions(void *s, const char *, void *o, uint64_t opts) {
    std::string a = str(s), b = str(o);
    if (opts & 64) {
        size_t i = 0, j = 0;
        while (i < a.size() && j < b.size()) {
            if (isdigit((uint8_t)a[i]) && isdigit((uint8_t)b[j])) {
                char *ea, *eb;
                unsigned long long x = strtoull(&a[i], &ea, 10), y = strtoull(&b[j], &eb, 10);
                if (x != y) return x < y ? -1 : 1;
                i = (size_t)(ea - &a[0]); j = (size_t)(eb - &b[0]);
            } else if (a[i] != b[j]) return a[i] < b[j] ? -1 : 1;
            else { ++i; ++j; }
        }
        return i < a.size() ? 1 : j < b.size() ? -1 : 0;
    }
    int c = opts & 1 ? strcasecmp(a.c_str(), b.c_str()) : a.compare(b);
    return c < 0 ? -1 : c > 0;
}
int64_t str_compare(void *s, const char *c, void *o) { return str_compareOptions(s, c, o, 0); }
void *str_split(const std::string &s, const std::function<size_t(size_t)> &sep) {
    void *a = new_array();
    size_t start = 0;
    for (size_t i = 0; i < s.size();) {
        size_t n = sep(i);
        if (!n) { ++i; continue; }
        array_push_owned(a, new_str(s.substr(start, i - start)));
        start = i += n;
    }
    array_push_owned(a, new_str(s.substr(start)));
    return autoreleased(a);
}
void *str_componentsByString(void *s, const char *, void *sep) {
    std::string t = str(s), q = str(sep);
    return str_split(t, [&](size_t i) { return !q.empty() && t.compare(i, q.size(), q) == 0 ? q.size() : (size_t)0; });
}
void *str_componentsBySet(void *s, const char *, void *set) {
    std::string t = str(s), q = payload(set)->str_val ? *payload(set)->str_val : "";
    return str_split(t, [&](size_t i) { return q.find(t[i]) != std::string::npos ? (size_t)1 : (size_t)0; });
}
void *str_trim(void *s, const char *, void *set) {
    std::string t = str(s), q = payload(set)->str_val ? *payload(set)->str_val : "";
    size_t a = t.find_first_not_of(q), b = t.find_last_not_of(q);
    return ns(a == std::string::npos ? "" : t.substr(a, b - a + 1));
}
void *charset(const char *chars) {
    void *o = new_object("NSCharacterSet");
    payload(o)->str_val = new std::string(chars);
    oh2_objc_mark_immortal(o);
    return o;
}
void *charset_whitespaceNewline(void *, const char *) { static void *s = charset(" \t\r\n\v\f"); return s; }
void *charset_whitespace(void *, const char *) { static void *s = charset(" \t"); return s; }
void *str_data(void *s, const char *, uint64_t) { std::string t = str(s); return autoreleased(oh2_objc_data_create(t.data(), t.size())); }
void *str_copy(void *s, const char *) {
    return *(void **)s == oh2_objc_get_class("NSMutableString") ? new_str(str(s)) : retain(s);
}
void *str_mutableCopy(void *s, const char *) {
    void *m = msg(msg(oh2_objc_get_class("NSMutableString"), "alloc"), "init");
    msg<void>(m, "setString:", s);
    return m;
}

/* ---------------------------------------------------------------- collections */

bool same(void *a, void *b) { return a == b || (a && b && msg<uint8_t>(a, "isEqual:", b)); }
size_t find_index(std::vector<void *> &v, void *o) {
    for (size_t i = 0; i < v.size(); ++i) if (same(v[i], o)) return i;
    return v.size();
}
std::vector<void *> &items(void *a) {
    static std::vector<void *> none;
    std::vector<void *> *v = a ? oh2_objc_array_storage(a, true) : nullptr;
    if (!v) { none.clear(); return none; }
    return *v;
}
void bad_index(const char *what, uint64_t i, size_t n) { LOGE("%s: index %llu beyond count %zu", what, (unsigned long long)i, n); }

uint64_t arr_indexOf(void *a, const char *, void *o) {
    auto &v = items(a);
    size_t i = find_index(v, o);
    return i == v.size() ? (uint64_t)INT64_MAX : i;
}
uint8_t arr_contains(void *a, const char *, void *o) { auto &v = items(a); return find_index(v, o) < v.size(); }
void arr_removeAt(void *a, const char *sel, uint64_t i) {
    auto &v = items(a);
    if (i >= v.size()) return bad_index(sel, i, v.size());
    void *o = v[(size_t)i];
    v.erase(v.begin() + (long)i);
    release(o);
}
void arr_removeLast(void *a, const char *sel) { auto &v = items(a); if (!v.empty()) arr_removeAt(a, sel, v.size() - 1); }
void arr_remove(void *a, const char *sel, void *o) {
    auto &v = items(a);
    retain(o);
    for (size_t i = v.size(); i-- > 0;) if (same(v[i], o)) arr_removeAt(a, sel, i);
    release(o);
}
void arr_insert(void *a, const char *sel, void *o, uint64_t i) {
    auto &v = items(a);
    if (!o || i > v.size()) return bad_index(sel, i, v.size());
    v.insert(v.begin() + (long)i, retain(o));
}
void arr_replace(void *a, const char *sel, uint64_t i, void *o) {
    auto &v = items(a);
    if (!o || i >= v.size()) return bad_index(sel, i, v.size());
    void *old = v[(size_t)i];
    v[(size_t)i] = retain(o);
    release(old);
}
void arr_setAt(void *a, const char *sel, void *o, uint64_t i) {
    if (i == items(a).size()) arr_insert(a, sel, o, i);
    else arr_replace(a, sel, i, o);
}
void arr_exchange(void *a, const char *sel, uint64_t i, uint64_t j) {
    auto &v = items(a);
    if (i >= v.size() || j >= v.size()) return bad_index(sel, std::max(i, j), v.size());
    std::swap(v[(size_t)i], v[(size_t)j]);
}
void arr_addFrom(void *a, const char *, void *b) {
    std::vector<void *> src = items(b);
    for (void *o : src) oh2_objc_array_add(a, o);
}
void arr_removeIn(void *a, const char *sel, void *b) {
    std::vector<void *> src = items(b);
    for (void *o : src) arr_remove(a, sel, o);
}
void *arr_dup(void *a, const char * = nullptr) {
    auto &v = items(a);
    return oh2_objc_array_create((const void **)v.data(), v.size());
}
void *arr_withArray(void *, const char *, void *b) { return autoreleased(arr_dup(b)); }
void *arr_initWithArray(void *self, const char *sel, void *b) { arr_addFrom(self, sel, b); return self; }
void *arr_sub(void *a, const char *sel, Range r) {
    auto &v = items(a);
    if (r.location + r.length > v.size()) { bad_index(sel, r.location + r.length, v.size()); return autoreleased(new_array()); }
    return autoreleased(oh2_objc_array_create((const void **)v.data() + r.location, (size_t)r.length));
}
void *arr_join(void *a, const char *, void *sep) {
    std::string out, q = str(sep);
    bool first = true;
    for (void *o : items(a)) { if (!first) out += q; first = false; out += str(o); }
    return ns(out);
}
void *arr_sorted(void *a, const char *, void *block) {
    struct Cmp { void *isa; int32_t f, r; int64_t (*fn)(void *, void *, void *); };
    void *out = arr_dup(a);
    auto &v = items(out);
    std::stable_sort(v.begin(), v.end(), [block](void *x, void *y) { return ((Cmp *)block)->fn(block, x, y) < 0; });
    return autoreleased(out);
}
uint8_t arr_isEqual(void *a, const char *, void *b) {
    if (a == b) return 1;
    if (!is_kind(b, "NSArray") || items(a).size() != items(b).size()) return 0;
    for (size_t i = 0; i < items(a).size(); ++i) if (!same(items(a)[i], items(b)[i])) return 0;
    return 1;
}

void *dict_dup(void *d, const char * = nullptr) {
    void *out = oh2_objc_dict_create();
    if (auto *m = d ? oh2_objc_dict_storage(d, false) : nullptr) for (auto &kv : *m) oh2_objc_dict_set(out, kv.first.c_str(), kv.second);
    return out;
}
void *dict_withDict(void *, const char *, void *d) { return autoreleased(dict_dup(d)); }
void *dict_initWithDict(void *self, const char *, void *d) {
    if (auto *m = d ? oh2_objc_dict_storage(d, false) : nullptr) for (auto &kv : *m) oh2_objc_dict_set(self, kv.first.c_str(), kv.second);
    return self;
}
void *dict_empty(void *, const char *) { return autoreleased(oh2_objc_dict_create()); }
void dict_removeKey(void *d, const char *, void *key) { if (key) msg<void>(d, "setObject:forKey:", (void *)nullptr, key); }
void dict_removeAll(void *d, const char *) {
    auto *m = oh2_objc_dict_storage(d, false);
    if (!m) return;
    std::unordered_map<std::string, void *> old;
    old.swap(*m);
    for (auto &kv : old) release(kv.second);
}
void *dict_keys(void *d, const char *) { return autoreleased(oh2_objc_dict_all_keys(d)); }
void *dict_values(void *d, const char *) {
    void *a = new_array();
    if (auto *m = oh2_objc_dict_storage(d, false)) for (auto &kv : *m) oh2_objc_array_add(a, kv.second);
    return autoreleased(a);
}
/* NSEnumerator over an array it owns. */
void enum_dealloc(void *e) { release(payload(e)->object); }
void *enumerator(void *owned_array) {
    void *e = new_object("NSEnumerator");
    payload(e)->object = owned_array;
    oh2_objc_set_dealloc(e, &enum_dealloc);
    return autoreleased(e);
}
void *arr_enumerator(void *a, const char *) { return enumerator(arr_dup(a)); }
void *arr_reverseEnumerator(void *a, const char *) {
    void *copy = arr_dup(a);
    std::reverse(items(copy).begin(), items(copy).end());
    return enumerator(copy);
}
void *dict_keyEnumerator(void *d, const char *) { return enumerator(oh2_objc_dict_all_keys(d)); }
void *enum_next(void *e, const char *) {
    auto &v = items(payload(e)->object);
    return payload(e)->enum_index < v.size() ? v[payload(e)->enum_index++] : nullptr;
}

struct FastEnum { uint64_t state; void **items; uint64_t *mutations; uint64_t extra[5]; };
uint64_t dict_enumerate(void *d, const char *, FastEnum *st, void **buf, uint64_t len) {
    static uint64_t never = 0;
    if (st->state == 0) {
        /* One key array per loop, kept alive by the surrounding pool. */
        st->extra[0] = (uint64_t)(uintptr_t)dict_keys(d, nullptr);
        st->mutations = &never;
    }
    auto &keys = items((void *)(uintptr_t)st->extra[0]);
    uint64_t n = std::min<uint64_t>(len, keys.size() - std::min<uint64_t>(st->state, keys.size()));
    for (uint64_t i = 0; i < n; ++i) buf[i] = keys[(size_t)(st->state + i)];
    st->items = buf;
    st->state += n;
    return n;
}

/* Weak table: entries vanish when their object is deallocated. */
std::vector<void **> *table_slots(void *t, bool create) {
    auto *&v = *(std::vector<void **> **)&payload(t)->object;
    if (!v && create) v = new std::vector<void **>();
    return v;
}
void table_dealloc(void *t) {
    if (auto *v = table_slots(t, false)) {
        for (void **s : *v) { oh2_objc_weak_store(s, nullptr, 1); delete s; }
        delete v;
    }
}
void *table_weak(void *, const char *) {
    void *t = new_object("NSHashTable");
    table_slots(t, true);
    oh2_objc_set_dealloc(t, &table_dealloc);
    return autoreleased(t);
}
void table_remove(void *t, const char *, void *o) {
    auto *v = table_slots(t, true);
    for (size_t i = v->size(); i-- > 0;) if (*(*v)[i] == o || !*(*v)[i]) {
        oh2_objc_weak_store((*v)[i], nullptr, 1);
        delete (*v)[i];
        v->erase(v->begin() + (long)i);
    }
}
void table_add(void *t, const char *sel, void *o) {
    if (!o) return;
    table_remove(t, sel, o);
    void **slot = new void *(nullptr);
    oh2_objc_weak_store(slot, o, 0);
    table_slots(t, true)->push_back(slot);
}
void *table_all(void *t, const char *) {
    void *a = new_array();
    for (void **s : *table_slots(t, true)) array_push_owned(a, oh2_objc_weak_load_retained(s));
    return autoreleased(a);
}
uint8_t table_contains(void *t, const char *, void *o) {
    for (void **s : *table_slots(t, true)) if (*s == o) return o != nullptr;
    return 0;
}
uint64_t table_count(void *t, const char *sel) { return items(table_all(t, sel)).size(); }
uint64_t table_enumerate(void *t, const char *sel, FastEnum *st, void **buf, uint64_t len) {
    static uint64_t never = 0;
    if (st->state == 0) { st->extra[0] = (uint64_t)(uintptr_t)table_all(t, sel); st->mutations = &never; }
    auto &v = items((void *)(uintptr_t)st->extra[0]);
    uint64_t n = 0;
    while (n < len && st->state < v.size()) buf[n++] = v[(size_t)st->state++];
    st->items = buf;
    return n;
}

/* ---------------------------------------------------------------- dates */

double date_unix(void *d) { return payload(d)->date_ref + kEpoch2001; }
struct tm local_tm(void *d) { time_t t = (time_t)floor(date_unix(d)); struct tm tm = {}; localtime_r(&t, &tm); return tm; }
void *date_since1970(void *, const char *, double s) { return autoreleased(new_date(s - kEpoch2001)); }
double date_sinceDate(void *a, const char *, void *b) { return payload(a)->date_ref - (b ? payload(b)->date_ref : 0); }
int64_t date_compare(void *a, const char *c, void *b) { double d = date_sinceDate(a, c, b); return d < 0 ? -1 : d > 0; }
uint8_t date_isEqual(void *a, const char *, void *b) { return a == b || (is_kind(b, "NSDate") && payload(a)->date_ref == payload(b)->date_ref); }
void *singleton(void *cls, const char *) {
    static std::unordered_map<void *, void *> made;
    void *&o = made[cls];
    if (!o) { o = oh2_objc_alloc_instance(cls, sizeof(NSOpaquePayload)); oh2_objc_mark_immortal(o); }
    return o;
}
uint8_t cal_sameDay(void *, const char *, void *a, void *b) {
    if (!a || !b) return 0;
    struct tm x = local_tm(a), y = local_tm(b);
    return x.tm_year == y.tm_year && x.tm_yday == y.tm_yday;
}
void fmt_setFormat(void *f, const char *, void *s) {
    delete payload(f)->str_val;
    payload(f)->str_val = new std::string(str(s));
}
void *fmt_string(void *f, const char *, void *date) {
    if (!date) return nullptr;
    struct tm tm = local_tm(date);
    std::string p = payload(f)->str_val ? *payload(f)->str_val : "yyyy-MM-dd", out;
    for (size_t i = 0; i < p.size();) {
        char c = p[i], b[32];
        size_t n = 1;
        while (i + n < p.size() && p[i + n] == c) ++n;
        i += n;
        auto num = [&](int v) { snprintf(b, sizeof(b), "%0*d", (int)n, v); out += b; };
        switch (c) {
            case 'y': n == 2 ? num(tm.tm_year % 100) : num(tm.tm_year + 1900); break;
            case 'M': case 'L':
                if (n <= 2) num(tm.tm_mon + 1);
                else { strftime(b, sizeof(b), n == 3 ? "%b" : "%B", &tm); out += b; }
                break;
            case 'd': num(tm.tm_mday); break;
            case 'D': num(tm.tm_yday + 1); break;
            case 'H': num(tm.tm_hour); break;
            case 'h': num((tm.tm_hour + 11) % 12 + 1); break;
            case 'm': num(tm.tm_min); break;
            case 's': num(tm.tm_sec); break;
            case 'a': out += tm.tm_hour < 12 ? "AM" : "PM"; break;
            case 'E': strftime(b, sizeof(b), n < 4 ? "%a" : "%A", &tm); out += b; break;
            default: out.append(n, c);
        }
    }
    return ns(out);
}

/* ---------------------------------------------------------------- bundle and localisation */

void *load_strings(const std::string &lang) {
    std::string d;
    if (!read_file(bundle(lang + ".lproj/Localizable.strings"), d)) return nullptr;
    void *m = parse_plist(d);
    return m ? m : parse_strings(d);
}
std::string language() { const char *l = getenv("TW_LANG"); return l && *l ? std::string(l).substr(0, 2) : "en"; }
void *bundle_localized(void *, const char *, void *key, void *fallback, void *) {
    static void *local = load_strings(language()), *english = load_strings("en");
    std::string k = str(key);
    void *v = local ? oh2_objc_dict_get(local, k.c_str()) : nullptr;
    if (!v && english) v = oh2_objc_dict_get(english, k.c_str());
    if (v) return v;
    return fallback && !str(fallback).empty() ? fallback : key;
}
void *bundle_info(void *, const char *) {
    static void *info = nullptr;
    if (!info) {
        std::string d;
        if (read_file(bundle("Info.plist"), d)) info = parse_plist(d);
        if (!info) info = oh2_objc_dict_create();
    }
    return info;
}
void *bundle_infoKey(void *s, const char *c, void *key) { return oh2_objc_dict_get(bundle_info(s, c), str(key).c_str()); }
void *bundle_identifier(void *s, const char *c) { return oh2_objc_dict_get(bundle_info(s, c), "CFBundleIdentifier"); }
void *locale_languages(void *, const char *) {
    void *a = new_array();
    array_push_owned(a, new_str(language()));
    return autoreleased(a);
}
void *class_from_string(void *name) {
    std::string n = str(name);
    /* Game Center and iCloud do not exist here; the game has its own offline path for that. */
    if (n == "GKLocalPlayer" || n == "NSUbiquitousKeyValueStore") return nullptr;
    return oh2_objc_get_class(n.c_str());
}

/* ---------------------------------------------------------------- NSObject, notifications, delayed calls */

uint8_t obj_isEqual(void *a, const char *, void *b) { return a == b; }
uint64_t obj_hash(void *a, const char *) { return (uint64_t)(uintptr_t)a >> 4; }

struct Observer { void *token, *target; const char *sel; std::string name; void *object, *block; };
std::recursive_mutex g_note_mutex;
std::vector<Observer> g_observers;

void note_add(void *, const char *, void *target, const char *sel, void *name, void *object) {
    std::lock_guard<std::recursive_mutex> lk(g_note_mutex);
    g_observers.push_back({nullptr, target, oh2_objc_intern_selector(sel), str(name), object, nullptr});
}
void *note_addBlock(void *, const char *, void *name, void *object, void *, void *block) {
    std::lock_guard<std::recursive_mutex> lk(g_note_mutex);
    void *token = new_object("NSObject");
    oh2_objc_mark_immortal(token);
    g_observers.push_back({token, nullptr, nullptr, str(name), object, msg(block, "copy")});
    return token;
}
void note_removeNamed(void *, const char *, void *who, void *name, void *object) {
    std::lock_guard<std::recursive_mutex> lk(g_note_mutex);
    std::string n = str(name);
    for (size_t i = g_observers.size(); i-- > 0;) {
        Observer &o = g_observers[i];
        if ((o.target != who && o.token != who) || (name && o.name != n) || (object && o.object != object)) continue;
        release(o.block);
        g_observers.erase(g_observers.begin() + (long)i);
    }
}
void note_remove(void *s, const char *c, void *who) { note_removeNamed(s, c, who, nullptr, nullptr); }
void note_postInfo(void *, const char *, void *name, void *object, void *info) {
    std::vector<Observer> hit;
    std::string n = str(name);
    {
        std::lock_guard<std::recursive_mutex> lk(g_note_mutex);
        for (Observer &o : g_observers) {
            if ((o.name.empty() || o.name == n) && (!o.object || o.object == object)) hit.push_back(o);
        }
    }
    void *note = new_object("NSNotification");
    payload(note)->target = object;
    payload(note)->object = info;
    payload(note)->str_val = new std::string(n);
    struct Block { void *isa; int32_t f, r; void (*fn)(void *, void *); };
    for (Observer &o : hit) {
        if (o.block) ((Block *)o.block)->fn(o.block, note);
        else msg<void>(o.target, o.sel, note);
    }
    delete payload(note)->str_val;
    payload(note)->str_val = nullptr;
    autoreleased(note);
}
void note_post(void *s, const char *c, void *name, void *object) { note_postInfo(s, c, name, object, nullptr); }
void *note_object(void *n, const char *) { return payload(n)->target; }
void *note_userInfo(void *n, const char *) { return payload(n)->object; }

struct Delayed { double due; void *target; const char *sel; void *arg; };
std::mutex g_delayed_mutex;
std::vector<Delayed> g_delayed;

double mono() { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }

void obj_performAfter(void *self, const char *, const char *sel, void *arg, double delay) {
    std::lock_guard<std::mutex> lk(g_delayed_mutex);
    g_delayed.push_back({mono() + delay, retain(self), oh2_objc_intern_selector(sel), retain(arg)});
}
void obj_cancelPerforms(void *, const char *, void *target) {
    std::lock_guard<std::mutex> lk(g_delayed_mutex);
    for (size_t i = g_delayed.size(); i-- > 0;) if (g_delayed[i].target == target) {
        release(g_delayed[i].arg);
        release(target);
        g_delayed.erase(g_delayed.begin() + (long)i);
    }
}
void exception_raise(void *, const char *, void *name, void *format) {
    LOGE("NSException %s: %s", str(name).c_str(), str(format).c_str());
}

/* ---------------------------------------------------------------- C library pieces */

/* Darwin rand() is the Park-Miller generator, not bionic's random(). */
uint32_t g_rand_state = 1;
void darwin_srand(uint32_t s) { g_rand_state = s; }
long darwin_random(void) { return random(); }
void darwin_srandom(uint32_t s) { srandom(s); }

unsigned char *cc_md5(const void *data, uint32_t len, unsigned char *out) {
    static const uint8_t shift[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    std::string m((const char *)data, len);
    m += (char)0x80;
    while (m.size() % 64 != 56) m += (char)0;
    uint64_t bits = (uint64_t)len * 8;
    m.append((const char *)&bits, 8);
    uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    for (size_t o = 0; o < m.size(); o += 64) {
        uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3];
        memcpy(w, &m[o], 64);
        for (uint32_t i = 0; i < 64; ++i) {
            uint32_t f, g, r = i / 16;
            if (r == 0) { f = (b & c) | (~b & d); g = i; }
            else if (r == 1) { f = (d & b) | (~d & c); g = (5 * i + 1) % 16; }
            else if (r == 2) { f = b ^ c ^ d; g = (3 * i + 5) % 16; }
            else { f = c ^ (b | ~d); g = 7 * i % 16; }
            uint32_t x = a + f + (uint32_t)(int64_t)floor(fabs(sin((double)i + 1)) * 4294967296.0) + w[g];
            uint32_t s = shift[r][i % 4];
            a = d; d = c; c = b; b += x << s | x >> (32 - s);
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    }
    memcpy(out, h, 16);
    return out;
}

void *opt_class(void *obj) { return obj ? msg(obj, "class") : nullptr; }
uint8_t opt_isKind(void *obj, void *cls) { return obj ? msg<uint8_t>(obj, "isKindOfClass:", cls) : 0; }
uint8_t opt_responds(void *obj, const char *sel) { return obj ? msg<uint8_t>(obj, "respondsToSelector:", sel) : 0; }

/* Darwin sockaddr layouts differ, so interface enumeration reports nothing. */
int darwin_getifaddrs(void **out) { if (out) *out = nullptr; return 0; }
void darwin_freeifaddrs(void *) {}
const char *darwin_inet_ntop(int af, const void *src, char *dst, uint32_t size) {
    return inet_ntop(af == 30 ? AF_INET6 : af, src, dst, size);
}

/* ---------------------------------------------------------------- factory methods that forgot to autorelease */

constexpr size_t kMaxWrapped = 64;
using Factory = void *(*)(void *, const char *, uint64_t, uint64_t, uint64_t, uint64_t, double);
Factory g_wrapped[kMaxWrapped];
template <size_t I>
void *autoreleasing(void *self, const char *sel, uint64_t a, uint64_t b, uint64_t c, uint64_t d, double f) {
    return autoreleased(g_wrapped[I](self, sel, a, b, c, d, f));
}
template <size_t... I>
void wrap_all(const std::vector<std::pair<const char *, const char *>> &list, std::index_sequence<I...>) {
    static Factory thunks[] = {&autoreleasing<I>...};
    if (list.size() > kMaxWrapped) { LOGE("raise kMaxWrapped"); abort(); }
    for (size_t i = 0; i < list.size(); ++i) {
        bool meta = list[i].first[0] == '+';
        const char *cls = list[i].first + 1, *sel = oh2_objc_intern_selector(list[i].second);
        void *c = oh2_objc_get_class(cls);
        void *probe = meta ? c : oh2_objc_alloc_instance(c, 64);
        if (!oh2_objc_responds(probe, sel)) { LOGE("no %s %s to wrap", cls, sel); continue; }
        g_wrapped[i] = (Factory)oh2_objc_lookup_imp(probe, sel);
        if (meta) oh2_objc_register_class_method(cls, sel, (void *)thunks[i]);
        else { oh2_objc_register_instance_method(cls, sel, (void *)thunks[i]); release(probe); }
    }
}

} // namespace

extern "C" void *darwin_objc_dictWithObjectsAndKeys_impl(void *, const char *, void *first, char *sp) {
    void *d = oh2_objc_dict_create();
    void **arg = (void **)sp;
    for (void *obj = first; obj; obj = *arg++) {
        void *key = *arg++;
        if (!key) break;
        oh2_objc_dict_set(d, str(key).c_str(), obj);
    }
    return autoreleased(d);
}

extern "C" void *darwin_objc_stringByAppendingFormat_impl(void *self, const char *sel, const void *fmt, char *sp) {
    return ns(str(self) + str(darwin_objc_stringWithFormat_impl(self, sel, fmt, sp)));
}

/* Called every turn of the game loop. */
extern "C" void tw_foundation_run_delayed(void) {
    std::vector<Delayed> due;
    {
        std::lock_guard<std::mutex> lk(g_delayed_mutex);
        double now = mono();
        for (size_t i = 0; i < g_delayed.size();) {
            if (g_delayed[i].due > now) { ++i; continue; }
            due.push_back(g_delayed[i]);
            g_delayed.erase(g_delayed.begin() + (long)i);
        }
    }
    for (Delayed &d : due) {
        msg<void>(d.target, d.sel, d.arg);
        release(d.arg);
        release(d.target);
    }
}

extern "C" void tw_foundation_flush(void) { ud_sync(nullptr, nullptr); }

extern "C" void tw_foundation_init(void) {
    oh2_set_describe_hook(&describe);
    mkdir(bundle("Documents").c_str(), 0700);

    /* The mutable classes carry older versions of some methods, which would hide
       these if only the base class were updated. */
    auto mutable_twin = [](const char *c) -> const char * {
        static const char *pairs[][2] = {{"NSString", "NSMutableString"}, {"NSArray", "NSMutableArray"},
                                         {"NSDictionary", "NSMutableDictionary"}, {"NSData", "NSMutableData"},
                                         {"NSSet", "NSMutableSet"}};
        for (auto &p : pairs) if (!strcmp(c, p[0])) return p[1];
        return nullptr;
    };
    auto cls = [&](const char *c, const char *s, auto f) {
        oh2_objc_register_class_method(c, s, (void *)f);
        if (const char *m = mutable_twin(c)) oh2_objc_register_class_method(m, s, (void *)f);
    };
    auto ins = [&](const char *c, const char *s, auto f) {
        oh2_objc_register_instance_method(c, s, (void *)f);
        if (const char *m = mutable_twin(c)) oh2_objc_register_instance_method(m, s, (void *)f);
    };
    auto sym = [](const char *s, auto f) { oh2_symbol_register_override(s, (void *)f); };

    /* Existing factories return +1; give them Cocoa's autoreleased convention. */
    wrap_all({
        {"+NSNumber", "numberWithInt:"}, {"+NSNumber", "numberWithInteger:"}, {"+NSNumber", "numberWithLongLong:"},
        {"+NSNumber", "numberWithShort:"}, {"+NSNumber", "numberWithUnsignedLong:"},
        {"+NSNumber", "numberWithUnsignedLongLong:"}, {"+NSNumber", "numberWithUnsignedInteger:"},
        {"+NSData", "data"}, {"+NSData", "dataWithBytes:length:"}, {"+NSData", "dataWithContentsOfFile:"},
        {"+NSData", "dataWithContentsOfFile:options:error:"},
        {"+NSArray", "array"}, {"+NSArray", "arrayWithObject:"}, {"+NSArray", "arrayWithObjects:count:"},
        {"+NSDictionary", "dictionaryWithObject:forKey:"}, {"+NSDictionary", "dictionaryWithObjects:forKeys:count:"},
        {"+NSURL", "fileURLWithPath:"}, {"+NSURL", "URLWithString:"},
        {"-NSURL", "path"},
        {"+NSString", "stringWithContentsOfFile:encoding:error:"},
        {"-NSString", "stringByAppendingString:"}, {"-NSString", "stringByAppendingPathComponent:"},
        {"-NSString", "stringByDeletingPathExtension"}, {"-NSString", "stringByDeletingLastPathComponent"},
        {"-NSString", "pathExtension"}, {"-NSString", "lastPathComponent"},
        {"-NSString", "lowercaseString"}, {"-NSString", "uppercaseString"},
        {"-NSString", "stringByReplacingOccurrencesOfString:withString:"},
        {"-NSBundle", "bundlePath"}, {"-NSBundle", "resourcePath"}, {"-NSBundle", "pathForResource:ofType:"},
        {"-NSObject", "description"}, {"-NSSet", "allObjects"},
       
        {"-NSFileManager", "contentsOfDirectoryAtPath:error:"},
    }, std::make_index_sequence<kMaxWrapped>());

    ins("NSObject", "isEqual:", obj_isEqual);
    ins("NSObject", "hash", obj_hash);
    ins("NSObject", "performSelector:withObject:afterDelay:", obj_performAfter);
    cls("NSObject", "cancelPreviousPerformRequestsWithTarget:", obj_cancelPerforms);
    cls("NSException", "raise:format:", exception_raise);

    cls("NSNumber", "numberWithBool:", num_bool);
    cls("NSNumber", "numberWithDouble:", num_double);
    cls("NSNumber", "numberWithFloat:", num_float);
    cls("NSNumber", "numberWithChar:", num_char);
    ins("NSNumber", "boolValue", num_boolValue);
    ins("NSNumber", "isEqual:", num_isEqual);
    ins("NSNumber", "isEqualToNumber:", num_isEqual);
    ins("NSNumber", "compare:", num_compare);
    ins("NSNumber", "stringValue", num_string);
    ins("NSNumber", "description", num_string);
    ins("NSDate", "description", num_string);

    cls("NSValue", "valueWithBytes:objCType:", value_withBytes);
    cls("NSValue", "valueWithCGPoint:", value_withPoint);
    cls("NSValue", "valueWithCGSize:", value_withPoint);
    cls("NSValue", "valueWithCGRect:", value_withRect);
    ins("NSValue", "getValue:", value_get);
    ins("NSValue", "CGPointValue", value_point);
    ins("NSValue", "CGSizeValue", value_point);
    ins("NSValue", "CGRectValue", value_rect);

    ins("NSString", "length", str_length);
    ins("NSString", "characterAtIndex:", str_charAt);
    ins("NSString", "substringToIndex:", str_to);
    ins("NSString", "substringFromIndex:", str_from);
    ins("NSString", "substringWithRange:", str_range);
    ins("NSString", "containsString:", str_contains);
    ins("NSString", "isEqual:", str_isEqual);
    ins("NSString", "isEqualToString:", str_isEqual);
    ins("NSString", "compare:", str_compare);
    ins("NSString", "compare:options:", str_compareOptions);
    ins("NSString", "componentsSeparatedByString:", str_componentsByString);
    ins("NSString", "componentsSeparatedByCharactersInSet:", str_componentsBySet);
    ins("NSString", "stringByTrimmingCharactersInSet:", str_trim);
    ins("NSString", "stringByAppendingFormat:", darwin_objc_stringByAppendingFormat);
    ins("NSString", "dataUsingEncoding:", str_data);
    ins("NSString", "writeToFile:atomically:encoding:error:", str_writeToFile);
    ins("NSString", "copy", str_copy);
    ins("NSString", "mutableCopy", str_mutableCopy);
    cls("NSCharacterSet", "whitespaceAndNewlineCharacterSet", charset_whitespaceNewline);
    cls("NSCharacterSet", "whitespaceCharacterSet", charset_whitespace);

    cls("NSArray", "arrayWithContentsOfFile:", arr_withFile);
    cls("NSMutableArray", "arrayWithContentsOfFile:", arr_withFile);
    cls("NSArray", "arrayWithArray:", arr_withArray);
    ins("NSArray", "initWithContentsOfFile:", arr_initWithFile);
    ins("NSArray", "initWithArray:", arr_initWithArray);
    ins("NSArray", "writeToFile:atomically:", plist_writeToFile);
    ins("NSArray", "indexOfObject:", arr_indexOf);
    ins("NSArray", "containsObject:", arr_contains);
    ins("NSArray", "subarrayWithRange:", arr_sub);
    ins("NSArray", "componentsJoinedByString:", arr_join);
    ins("NSArray", "sortedArrayUsingComparator:", arr_sorted);
    ins("NSArray", "isEqual:", arr_isEqual);
    oh2_objc_ensure_class("NSEnumerator", "NSObject");
    ins("NSArray", "objectEnumerator", arr_enumerator);
    ins("NSArray", "reverseObjectEnumerator", arr_reverseEnumerator);
    ins("NSEnumerator", "nextObject", enum_next);
    ins("NSDictionary", "keyEnumerator", dict_keyEnumerator);
    ins("NSArray", "isEqualToArray:", arr_isEqual);
    ins("NSArray", "copy", (void *(*)(void *, const char *))arr_dup);
    ins("NSArray", "mutableCopy", (void *(*)(void *, const char *))arr_dup);
    ins("NSMutableArray", "removeObjectAtIndex:", arr_removeAt);
    ins("NSMutableArray", "removeLastObject", arr_removeLast);
    ins("NSMutableArray", "removeObject:", arr_remove);
    ins("NSMutableArray", "removeObjectsInArray:", arr_removeIn);
    ins("NSMutableArray", "insertObject:atIndex:", arr_insert);
    ins("NSMutableArray", "replaceObjectAtIndex:withObject:", arr_replace);
    ins("NSMutableArray", "setObject:atIndex:", arr_setAt);
    ins("NSMutableArray", "setObject:atIndexedSubscript:", arr_setAt);
    ins("NSMutableArray", "exchangeObjectAtIndex:withObjectAtIndex:", arr_exchange);
    ins("NSMutableArray", "addObjectsFromArray:", arr_addFrom);

    for (const char *c : {"NSDictionary", "NSMutableDictionary"}) {
        cls(c, "dictionary", dict_empty);
        cls(c, "dictionaryWithContentsOfFile:", dict_withFile);
        cls(c, "dictionaryWithObjectsAndKeys:", darwin_objc_dictWithObjectsAndKeys);
        ins(c, "initWithContentsOfFile:", dict_initWithFile);
        ins(c, "writeToFile:atomically:", plist_writeToFile);
        ins(c, "countByEnumeratingWithState:objects:count:", dict_enumerate);
    }
    cls("NSDictionary", "dictionaryWithDictionary:", dict_withDict);
    ins("NSDictionary", "initWithDictionary:", dict_initWithDict);
    ins("NSDictionary", "allKeys", dict_keys);
    ins("NSDictionary", "allValues", dict_values);
    ins("NSDictionary", "copy", (void *(*)(void *, const char *))dict_dup);
    ins("NSDictionary", "mutableCopy", (void *(*)(void *, const char *))dict_dup);
    ins("NSMutableDictionary", "removeObjectForKey:", dict_removeKey);
    ins("NSMutableDictionary", "removeAllObjects", dict_removeAll);

    cls("NSHashTable", "weakObjectsHashTable", table_weak);
    ins("NSHashTable", "addObject:", table_add);
    ins("NSHashTable", "removeObject:", table_remove);
    ins("NSHashTable", "containsObject:", table_contains);
    ins("NSHashTable", "allObjects", table_all);
    ins("NSHashTable", "count", table_count);
    ins("NSHashTable", "countByEnumeratingWithState:objects:count:", table_enumerate);

    ins("NSData", "writeToFile:atomically:", data_writeToFile);
    cls("NSPropertyListSerialization", "propertyListWithData:options:format:error:", plist_withData);
    cls("NSPropertyListSerialization", "dataWithPropertyList:format:options:error:", plist_toData);
    cls("NSKeyedArchiver", "archiveRootObject:toFile:", archive_toFile);
    cls("NSKeyedArchiver", "archivedDataWithRootObject:", archive_data);
    cls("NSKeyedArchiver", "archivedDataWithRootObject:requiringSecureCoding:error:", archive_data_secure);
    cls("NSKeyedUnarchiver", "unarchiveObjectWithFile:", unarchive_file);
    cls("NSKeyedUnarchiver", "unarchiveObjectWithData:", unarchive_data);

    ins("NSUserDefaults", "objectForKey:", ud_object);
    ins("NSUserDefaults", "stringForKey:", ud_object);
    ins("NSUserDefaults", "arrayForKey:", ud_array);
    ins("NSUserDefaults", "dictionaryForKey:", ud_dict);
    ins("NSUserDefaults", "integerForKey:", ud_integer);
    ins("NSUserDefaults", "floatForKey:", ud_float);
    ins("NSUserDefaults", "doubleForKey:", ud_double);
    ins("NSUserDefaults", "boolForKey:", ud_bool);
    ins("NSUserDefaults", "setObject:forKey:", ud_set);
    ins("NSUserDefaults", "setInteger:forKey:", ud_setInteger);
    ins("NSUserDefaults", "setBool:forKey:", ud_setBool);
    ins("NSUserDefaults", "setFloat:forKey:", ud_setFloat);
    ins("NSUserDefaults", "setDouble:forKey:", ud_setDouble);
    ins("NSUserDefaults", "removeObjectForKey:", ud_remove);
    ins("NSUserDefaults", "synchronize", ud_sync);

    cls("NSDate", "dateWithTimeIntervalSince1970:", date_since1970);
    ins("NSDate", "timeIntervalSinceDate:", date_sinceDate);
    ins("NSDate", "compare:", date_compare);
    ins("NSDate", "isEqual:", date_isEqual);
    ins("NSDate", "isEqualToDate:", date_isEqual);
    cls("NSCalendar", "currentCalendar", singleton);
    ins("NSCalendar", "isDate:inSameDayAsDate:", cal_sameDay);
    ins("NSDateFormatter", "setDateFormat:", fmt_setFormat);
    ins("NSDateFormatter", "stringFromDate:", fmt_string);

    ins("NSBundle", "localizedStringForKey:value:table:", bundle_localized);
    ins("NSBundle", "infoDictionary", bundle_info);
    ins("NSBundle", "objectForInfoDictionaryKey:", bundle_infoKey);
    ins("NSBundle", "bundleIdentifier", bundle_identifier);
    cls("NSLocale", "preferredLanguages", locale_languages);

    ins("NSNotificationCenter", "addObserver:selector:name:object:", note_add);
    ins("NSNotificationCenter", "addObserverForName:object:queue:usingBlock:", note_addBlock);
    ins("NSNotificationCenter", "removeObserver:", note_remove);
    ins("NSNotificationCenter", "removeObserver:name:object:", note_removeNamed);
    ins("NSNotificationCenter", "postNotificationName:object:", note_post);
    ins("NSNotificationCenter", "postNotificationName:object:userInfo:", note_postInfo);
    ins("NSNotification", "object", note_object);
    ins("NSNotification", "userInfo", note_userInfo);

    sym("_NSClassFromString", class_from_string);
    sym("_objc_opt_class", opt_class);
    sym("_objc_opt_isKindOfClass", opt_isKind);
    sym("_objc_opt_respondsToSelector", opt_responds);
    sym("_CC_MD5", cc_md5);
    sym("_srand", darwin_srand);
    sym("_random", darwin_random);
    sym("_srandom", darwin_srandom);
    sym("_arc4random", (uint32_t (*)(void))arc4random);
    sym("_arc4random_uniform", (uint32_t (*)(uint32_t))arc4random_uniform);
    sym("_inet_ntop", darwin_inet_ntop);
    sym("_gai_strerror", gai_strerror);
    sym("_getifaddrs", darwin_getifaddrs);
    sym("_freeifaddrs", darwin_freeifaddrs);
}
