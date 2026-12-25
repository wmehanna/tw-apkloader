/* Registers the C library replacements. */

#include "libc_wrapper.h"

void oh2_libc_wrapper_register_symbols(void (*reg_fn)(const char *sym_name, void *addr)) {
    if (!reg_fn) return;

    /* Errno */
    reg_fn("___error", (void *)&oh2_darwin_error);

    /* File / Path / I/O / Memory */
    reg_fn("_fopen",    (void *)&oh2_darwin_fopen);
    reg_fn("_fread",    (void *)&oh2_darwin_fread);
    reg_fn("_fseek",    (void *)&oh2_darwin_fseek);
    reg_fn("_fclose",   (void *)&oh2_darwin_fclose);
    reg_fn("_close",    (void *)&oh2_darwin_close);
    reg_fn("_malloc",   (void *)&oh2_darwin_malloc);

    /* Network */
    oh2_register_network(reg_fn);
}
