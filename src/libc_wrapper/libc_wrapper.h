#ifndef OH2_LIBC_WRAPPER_H
#define OH2_LIBC_WRAPPER_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Paths and registration */
void        oh2_libc_wrapper_set_bundle_root(const char *root);
const char *oh2_libc_wrapper_get_bundle_root(void);
int         oh2_libc_wrapper_translate_path(const char *darwin_path, char *out_buf, size_t out_sz);

void oh2_libc_wrapper_register_symbols(void (*reg_fn)(const char *sym_name, void *addr));

/* errno_wrapper.c */
int  oh2_linux_to_darwin_errno(int linux_err);
int  oh2_darwin_to_linux_errno(int darwin_err);
void oh2_sync_darwin_errno(void);
int *oh2_darwin_error(void);

/* open_wrapper.c */
int   oh2_translate_darwin_open_flags(int d_flags);
int   oh2_darwin_open_impl(const char *path, int d_flags, char *darwin_sp);
FILE *oh2_darwin_fopen(const char *path, const char *mode);
size_t oh2_darwin_fread(void *ptr, size_t size, size_t nmemb, FILE *stream);
int   oh2_darwin_fseek(FILE *stream, long offset, int whence);
int   oh2_darwin_fclose(FILE *stream);
int   oh2_darwin_close(int fd);
void *oh2_darwin_malloc(size_t size);

/* network.c */
void oh2_register_network(void (*reg_fn)(const char *sym_name, void *addr));

#ifdef __cplusplus
}
#endif

#endif /* OH2_LIBC_WRAPPER_H */
