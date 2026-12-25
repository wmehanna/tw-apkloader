#ifndef OH2_RUNTIME_H
#define OH2_RUNTIME_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int  oh2_runtime_init(const char *bundle_root);

/* Called by oh2_runtime_init */
void oh2_m2_register_objc_runtime(void);
void oh2_m2_register_ui_bridges(void);
void oh2_m2_register_ns_bridges(void);
void oh2_m2_register_framework_stubs(void);

/* Main thread and screen */
void  oh2_runtime_drain_timers(void);
void  oh2_set_ios_main_thread(void);
int   oh2_is_ios_main_thread(void);
void  oh2_ui_set_screen_dimensions(uint32_t width_px, uint32_t height_px, double scale);
void  oh2_ui_set_physical_dimensions(uint32_t width_px, uint32_t height_px);

/* NSSet */
void  *oh2_objc_set_create(void *const *items, size_t count);
void   oh2_objc_set_add(void *set_obj, void *item);

#ifdef __cplusplus
}
#endif

#endif /* OH2_RUNTIME_H */
