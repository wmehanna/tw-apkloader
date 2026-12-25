/* Brings up the runtime bridges in the order they depend on each other. */

#include "oh2_runtime.h"
#include "../loader/macho_loader.h"
#include "../libc_wrapper/libc_wrapper.h"

static void register_symbol(const char *name, void *addr) { oh2_symbol_register_override(name, addr); }

extern "C" int oh2_runtime_init(const char *bundle_root) {
    static bool initialized = false;
    if (bundle_root && bundle_root[0]) {
        oh2_libc_wrapper_set_bundle_root(bundle_root);
        oh2_objc_set_bundle_root(bundle_root);
    }
    if (initialized) return 0;
    initialized = true;

    oh2_symbol_resolver_init(nullptr);
    oh2_libc_wrapper_register_symbols(&register_symbol);
    oh2_variadic_set_open_handler(&oh2_darwin_open_impl);

    oh2_m2_register_objc_runtime();
    oh2_m2_register_ui_bridges();
    oh2_m2_register_ns_bridges();
    oh2_m2_register_framework_stubs();
    return 0;
}
