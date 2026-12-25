/*
 * EAGL, CoreGraphics bitmap and GLES 1.1 bridge.
 *
 * iOS has no default framebuffer: the game renders into a framebuffer whose
 * colour renderbuffer is backed by its CAEAGLLayer. Here that framebuffer is
 * the EGL window surface, so its id is mapped to 0. All others are real.
 */
#include "macho_loader.h"
#include "tw_platform.h"

#include <EGL/egl.h>
#define GL_GLEXT_PROTOTYPES 1
#include <GLES/gl.h>
#include <GLES/glext.h>
#include <android/log.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "TW_GL", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "TW_GL", __VA_ARGS__)

namespace {

/* ---------------------------------------------------------------- CoreGraphics */

struct Point { double x, y; };
struct Size { double width, height; };
struct Rect { double x, y, width, height; };
struct Affine { double a, b, c, d, tx, ty; };

struct Image { int width, height; uint8_t *rgba; };   /* premultiplied */
struct Context { size_t width, height, stride, bpp; uint8_t *data; Affine ctm; };

Rect g_rect_zero = {0, 0, 0, 0};
Affine g_identity = {1, 0, 0, 1, 0, 0};
int g_color_space;

void *color_space_create(void) { return &g_color_space; }
void color_space_release(void *) {}

void *context_create(void *data, size_t w, size_t h, size_t, size_t stride, void *, uint32_t info) {
    bool alpha_only = (info & 0x1F) == 7;
    return new Context{w, h, stride, (size_t)(alpha_only ? 1 : 4), (uint8_t *)data, g_identity};
}
void context_release(void *c) { delete (Context *)c; }

/* t applied before the current matrix, as CoreGraphics does. */
void context_concat(void *ctx, Affine t) {
    Context *c = (Context *)ctx;
    Affine m = c->ctm;
    c->ctm = {t.a * m.a + t.b * m.c, t.a * m.b + t.b * m.d,
              t.c * m.a + t.d * m.c, t.c * m.b + t.d * m.d,
              t.tx * m.a + t.ty * m.c + m.tx, t.tx * m.b + t.ty * m.d + m.ty};
}
void context_translate(void *ctx, double x, double y) { context_concat(ctx, {1, 0, 0, 1, x, y}); }

/* The game only ever clears the whole bitmap. */
void context_clear(void *ctx, Rect) {
    Context *c = (Context *)ctx;
    if (c->data) memset(c->data, 0, c->stride * c->height);
}

/* Row 0 of the bitmap is its top, while user space has its origin at the bottom. */
void context_draw_image(void *ctx, Rect r, void *image) {
    Context *c = (Context *)ctx;
    Image *img = (Image *)image;
    if (!c || !img || !c->data || r.width <= 0 || r.height <= 0) return;
    const Affine &m = c->ctm;
    if (m.b != 0 || m.c != 0 || m.a <= 0 || m.d <= 0) { LOGE("rotated image drawing is not supported"); return; }

    double x0 = r.x * m.a + m.tx, y0 = r.y * m.d + m.ty;
    double w = r.width * m.a, h = r.height * m.d;
    double top = (double)c->height - (y0 + h);
    double sx = img->width / w, sy = img->height / h;
    long dx0 = std::max(0L, lround(x0)), dx1 = std::min((long)c->width, lround(x0 + w));
    long dy0 = std::max(0L, lround(top)), dy1 = std::min((long)c->height, lround(top + h));
    bool copy = c->bpp == 4 && fabs(sx - 1) < 1e-9 && fabs(sy - 1) < 1e-9;

    for (long y = dy0; y < dy1; ++y) {
        uint8_t *dst = c->data + (size_t)y * c->stride + (size_t)dx0 * c->bpp;
        if (copy) {
            long iy = std::min((long)img->height - 1, y - lround(top)), ix = dx0 - lround(x0);
            memcpy(dst, img->rgba + ((size_t)iy * (size_t)img->width + (size_t)ix) * 4, (size_t)(dx1 - dx0) * 4);
            continue;
        }
        double fy = std::min(std::max(((double)y + 0.5 - top) * sy - 0.5, 0.0), img->height - 1.0);
        int iy = (int)fy, iy2 = std::min(iy + 1, img->height - 1);
        double ty = fy - iy;
        for (long x = dx0; x < dx1; ++x, dst += c->bpp) {
            double fx = std::min(std::max(((double)x + 0.5 - x0) * sx - 0.5, 0.0), img->width - 1.0);
            int ix = (int)fx, ix2 = std::min(ix + 1, img->width - 1);
            double tx = fx - ix;
            auto px = [&](int cx, int cy, int ch) { return (double)img->rgba[((size_t)cy * (size_t)img->width + (size_t)cx) * 4 + (size_t)ch]; };
            for (size_t k = 0; k < c->bpp; ++k) {
                int ch = c->bpp == 1 ? 3 : (int)k;
                double v = (px(ix, iy, ch) * (1 - tx) + px(ix2, iy, ch) * tx) * (1 - ty) +
                           (px(ix, iy2, ch) * (1 - tx) + px(ix2, iy2, ch) * tx) * ty;
                dst[k] = (uint8_t)lround(v);
            }
        }
    }
}

size_t image_width(void *i) { return i ? (size_t)((Image *)i)->width : 0; }
size_t image_height(void *i) { return i ? (size_t)((Image *)i)->height : 0; }
uint32_t image_alpha_info(void *) { return 1; /* premultiplied last */ }
void *image_color_space(void *) { return &g_color_space; }

uint8_t rect_contains(Rect r, Point p) {
    return p.x >= r.x && p.x < r.x + r.width && p.y >= r.y && p.y < r.y + r.height;
}
uint8_t affine_is_identity(Affine t) { return memcmp(&t, &g_identity, sizeof(t)) == 0; }
Affine affine_scale(Affine t, double sx, double sy) { return {t.a * sx, t.b * sx, t.c * sy, t.d * sy, t.tx, t.ty}; }

Point point_from_string(void *str) {
    char b[256];
    const char *s = str ? darwin_cfstring_utf8(str, b, sizeof(b)) : nullptr;
    Point p = {0, 0};
    if (s && sscanf(s, " { %lf , %lf", &p.x, &p.y) != 2) p = {0, 0};
    return p;
}
Rect rect_from_string(void *str) {
    char b[256];
    const char *s = str ? darwin_cfstring_utf8(str, b, sizeof(b)) : nullptr;
    Rect r = {0, 0, 0, 0};
    if (s && sscanf(s, " { { %lf , %lf } , { %lf , %lf", &r.x, &r.y, &r.width, &r.height) != 4) r = {0, 0, 0, 0};
    return r;
}

/* ---------------------------------------------------------------- UIImage */

struct ImageObject { void *isa; Image *image; };
void image_dealloc(void *o) {
    Image *i = ((ImageObject *)o)->image;
    if (i) { free(i->rgba); delete i; }
}
void *image_init_file(void *self, const char *, void *path) {
    char b[1024];
    const char *p = path ? darwin_cfstring_utf8(path, b, sizeof(b)) : nullptr;
    int w = 0, h = 0;
    void *pixels = nullptr;
    if (!p || !tw_decode_image_file(p, &w, &h, &pixels)) {
        LOGE("cannot load image %s", p ? p : "(nil)");
        oh2_objc_release_object(self);
        return nullptr;
    }
    ((ImageObject *)self)->image = new Image{w, h, (uint8_t *)pixels};
    oh2_objc_set_dealloc(self, &image_dealloc);
    return self;
}
void *image_with_file(void *cls, const char *sel, void *path) {
    return image_init_file(oh2_objc_alloc_instance(cls, sizeof(ImageObject)), sel, path);
}
void *image_cgimage(void *self, const char *) { return ((ImageObject *)self)->image; }

/* ---------------------------------------------------------------- EGL */

EGLDisplay g_display = EGL_NO_DISPLAY;
EGLConfig  g_config = nullptr;
EGLContext g_context = EGL_NO_CONTEXT;
EGLSurface g_window_surface = EGL_NO_SURFACE;
EGLSurface g_idle_surface = EGL_NO_SURFACE;   /* keeps the context usable without a window */
uint32_t g_width = 0, g_height = 0;

GLuint g_window_fb = 0, g_window_rb = 0;      /* ids the game uses for the screen */
GLuint g_bound_fb = 0, g_bound_rb = 0;
void *g_current_context = nullptr;
void *g_layer = nullptr;

void *eagl_current(void *, const char *) { return g_current_context; }
uint8_t eagl_set_current(void *, const char *, void *ctx) { g_current_context = ctx; return 1; }
void *eagl_init(void *self, const char *, uint64_t) { return self; }
uint8_t eagl_storage(void *, const char *, uint64_t, void *drawable) {
    if (drawable) g_window_rb = g_bound_rb;
    return 1;
}
uint8_t eagl_present(void *, const char *, uint64_t) {
    if (g_window_surface != EGL_NO_SURFACE && !eglSwapBuffers(g_display, g_window_surface)) {
        LOGE("eglSwapBuffers failed: 0x%x", eglGetError());
    }
    return 1;
}
void layer_noop(void *, const char *, void *) {}
void *view_layer(void *, const char *) {
    if (!g_layer) {
        g_layer = oh2_objc_alloc_instance(oh2_objc_get_class("CAEAGLLayer"), 64);
        oh2_objc_mark_immortal(g_layer);
    }
    return g_layer;
}

/* ---------------------------------------------------------------- framebuffer objects */

void bind_framebuffer(GLenum target, GLuint fb) {
    g_bound_fb = fb;
    glBindFramebufferOES(target, fb == g_window_fb ? 0 : fb);
}
void bind_renderbuffer(GLenum target, GLuint rb) {
    g_bound_rb = rb;
    glBindRenderbufferOES(target, rb);
}
void attach_renderbuffer(GLenum target, GLenum attachment, GLenum rb_target, GLuint rb) {
    if (rb && rb == g_window_rb) {
        g_window_fb = g_bound_fb;
        glBindFramebufferOES(target, 0);
    } else if (!g_bound_fb || g_bound_fb != g_window_fb) {
        glFramebufferRenderbufferOES(target, attachment, rb_target, rb);
    }
}
GLenum framebuffer_status(GLenum target) {
    return g_bound_fb && g_bound_fb == g_window_fb ? GL_FRAMEBUFFER_COMPLETE_OES : glCheckFramebufferStatusOES(target);
}
void renderbuffer_parameter(GLenum target, GLenum name, GLint *out) {
    if (g_bound_rb && g_bound_rb == g_window_rb) {
        if (name == GL_RENDERBUFFER_WIDTH_OES) { *out = (GLint)g_width; return; }
        if (name == GL_RENDERBUFFER_HEIGHT_OES) { *out = (GLint)g_height; return; }
    }
    glGetRenderbufferParameterivOES(target, name, out);
}
/* Some drivers crash when asked to delete id 0, which the game does at startup. */
void delete_framebuffers(GLsizei n, const GLuint *ids) {
    for (GLsizei i = 0; i < n; ++i) {
        if (!ids[i]) continue;
        if (ids[i] == g_window_fb) g_window_fb = 0;
        if (ids[i] == g_bound_fb) g_bound_fb = 0;
        glDeleteFramebuffersOES(1, &ids[i]);
    }
}
void delete_renderbuffers(GLsizei n, const GLuint *ids) {
    for (GLsizei i = 0; i < n; ++i) {
        if (!ids[i]) continue;
        if (ids[i] == g_window_rb) g_window_rb = 0;
        if (ids[i] == g_bound_rb) g_bound_rb = 0;
        glDeleteRenderbuffersOES(1, &ids[i]);
    }
}
void get_integer(GLenum name, GLint *out) {
    if (name == GL_FRAMEBUFFER_BINDING_OES) *out = (GLint)g_bound_fb;
    else glGetIntegerv(name, out);
}

} // namespace

extern "C" void tw_gl_get_size(uint32_t *w, uint32_t *h) { *w = g_width; *h = g_height; }
extern "C" int tw_gl_has_window(void) { return g_window_surface != EGL_NO_SURFACE; }

/* Takes over the caller's reference to the window. */
extern "C" void tw_gl_set_window(ANativeWindow *window) {
    if (g_window_surface != EGL_NO_SURFACE) {
        eglMakeCurrent(g_display, g_idle_surface, g_idle_surface, g_context);
        eglDestroySurface(g_display, g_window_surface);
        g_window_surface = EGL_NO_SURFACE;
    }
    if (!window) return;
    /* The game lays itself out once; later window sizes are scaled by the compositor. */
    EGLint format = 0;
    eglGetConfigAttrib(g_display, g_config, EGL_NATIVE_VISUAL_ID, &format);
    ANativeWindow_setBuffersGeometry(window, (int32_t)g_width, (int32_t)g_height, format);
    g_window_surface = eglCreateWindowSurface(g_display, g_config, window, nullptr);
    ANativeWindow_release(window);   /* EGL holds its own */
    if (g_window_surface == EGL_NO_SURFACE ||
        !eglMakeCurrent(g_display, g_window_surface, g_window_surface, g_context)) {
        LOGE("cannot use the window surface: 0x%x", eglGetError());
        if (g_window_surface != EGL_NO_SURFACE) eglDestroySurface(g_display, g_window_surface);
        g_window_surface = EGL_NO_SURFACE;
        eglMakeCurrent(g_display, g_idle_surface, g_idle_surface, g_context);
        return;
    }
    eglSwapInterval(g_display, 1);
}

/* Must run on the game thread, which keeps the context for the whole session. */
extern "C" int tw_gl_init(ANativeWindow *window) {
    int w = ANativeWindow_getWidth(window), h = ANativeWindow_getHeight(window);
    if (w < h) std::swap(w, h);
    if (h <= 0) return -1;
    /* The layout needs at least 640 pixels of height. */
    if (h < 640) { w = w * 640 / h; h = 640; }
    g_width = (uint32_t)w;
    g_height = (uint32_t)h;

    const EGLint config_attrs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
                                   EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    const EGLint context_attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 1, EGL_NONE};
    const EGLint idle_attrs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    EGLint count = 0;
    g_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (g_display == EGL_NO_DISPLAY || !eglInitialize(g_display, nullptr, nullptr) ||
        !eglChooseConfig(g_display, config_attrs, &g_config, 1, &count) || count == 0) {
        LOGE("no OpenGL ES 1 display config: 0x%x", eglGetError());
        return -1;
    }
    g_context = eglCreateContext(g_display, g_config, EGL_NO_CONTEXT, context_attrs);
    g_idle_surface = eglCreatePbufferSurface(g_display, g_config, idle_attrs);
    if (g_context == EGL_NO_CONTEXT || g_idle_surface == EGL_NO_SURFACE) {
        LOGE("cannot create the OpenGL ES 1 context: 0x%x", eglGetError());
        return -1;
    }
    tw_gl_set_window(window);
    if (!tw_gl_has_window()) return -1;
    LOGI("%s, %s, %ux%u", (const char *)glGetString(GL_VERSION), (const char *)glGetString(GL_RENDERER), g_width, g_height);
    return 0;
}

extern "C" void tw_gl_init_bridges(void) {
    auto cls = [](const char *c, const char *s, auto f) { oh2_objc_register_class_method(c, s, (void *)f); };
    auto ins = [](const char *c, const char *s, auto f) { oh2_objc_register_instance_method(c, s, (void *)f); };
    auto sym = [](const char *s, auto f) { oh2_symbol_register_override(s, (void *)f); };

    cls("EAGLContext", "currentContext", eagl_current);
    cls("EAGLContext", "setCurrentContext:", eagl_set_current);
    ins("EAGLContext", "initWithAPI:", eagl_init);
    ins("EAGLContext", "renderbufferStorage:fromDrawable:", eagl_storage);
    ins("EAGLContext", "presentRenderbuffer:", eagl_present);
    ins("UIView", "layer", view_layer);
    ins("CAEAGLLayer", "setOpaque:", layer_noop);
    ins("CAEAGLLayer", "setDrawableProperties:", layer_noop);

    ins("UIImage", "initWithContentsOfFile:", image_init_file);
    cls("UIImage", "imageWithContentsOfFile:", image_with_file);
    ins("UIImage", "CGImage", image_cgimage);

    sym("_CGRectZero", &g_rect_zero);
    sym("_CGAffineTransformIdentity", &g_identity);
    sym("_CGAffineTransformIsIdentity", affine_is_identity);
    sym("_CGAffineTransformScale", affine_scale);
    sym("_CGRectContainsPoint", rect_contains);
    sym("_CGPointFromString", point_from_string);
    sym("_CGSizeFromString", point_from_string);
    sym("_CGRectFromString", rect_from_string);
    sym("_CGColorSpaceCreateDeviceRGB", color_space_create);
    sym("_CGColorSpaceRelease", color_space_release);
    sym("_CGBitmapContextCreate", context_create);
    sym("_CGContextRelease", context_release);
    sym("_CGContextClearRect", context_clear);
    sym("_CGContextConcatCTM", context_concat);
    sym("_CGContextTranslateCTM", context_translate);
    sym("_CGContextDrawImage", context_draw_image);
    sym("_CGImageGetAlphaInfo", image_alpha_info);
    sym("_CGImageGetColorSpace", image_color_space);
    sym("_CGImageGetHeight", image_height);
    sym("_CGImageGetWidth", image_width);

    sym("_glBindFramebufferOES", bind_framebuffer);
    sym("_glBindRenderbufferOES", bind_renderbuffer);
    sym("_glFramebufferRenderbufferOES", attach_renderbuffer);
    sym("_glCheckFramebufferStatusOES", framebuffer_status);
    sym("_glGetRenderbufferParameterivOES", renderbuffer_parameter);
    sym("_glDeleteFramebuffersOES", delete_framebuffers);
    sym("_glDeleteRenderbuffersOES", delete_renderbuffers);
    sym("_glGetIntegerv", get_integer);
    sym("_glBindBuffer", glBindBuffer);
    sym("_glBindTexture", glBindTexture);
    sym("_glBlendFunc", glBlendFunc);
    sym("_glBufferData", glBufferData);
    sym("_glClear", glClear);
    sym("_glClearColor", glClearColor);
    sym("_glColor4ub", glColor4ub);
    sym("_glColorPointer", glColorPointer);
    sym("_glDeleteBuffers", glDeleteBuffers);
    sym("_glDeleteTextures", glDeleteTextures);
    sym("_glDisable", glDisable);
    sym("_glDisableClientState", glDisableClientState);
    sym("_glDrawArrays", glDrawArrays);
    sym("_glDrawElements", glDrawElements);
    sym("_glEnable", glEnable);
    sym("_glEnableClientState", glEnableClientState);
    sym("_glFramebufferTexture2DOES", glFramebufferTexture2DOES);
    sym("_glGenBuffers", glGenBuffers);
    sym("_glGenFramebuffersOES", glGenFramebuffersOES);
    sym("_glGenRenderbuffersOES", glGenRenderbuffersOES);
    sym("_glGenTextures", glGenTextures);
    sym("_glLoadIdentity", glLoadIdentity);
    sym("_glMatrixMode", glMatrixMode);
    sym("_glOrthof", glOrthof);
    sym("_glPopMatrix", glPopMatrix);
    sym("_glPushMatrix", glPushMatrix);
    sym("_glRotatef", glRotatef);
    sym("_glScalef", glScalef);
    sym("_glScissor", glScissor);
    sym("_glTexCoordPointer", glTexCoordPointer);
    sym("_glTexEnvi", glTexEnvi);
    sym("_glTexImage2D", glTexImage2D);
    sym("_glTexParameteri", glTexParameteri);
    sym("_glTranslatef", glTranslatef);
    sym("_glVertexPointer", glVertexPointer);
    sym("_glViewport", glViewport);
}
