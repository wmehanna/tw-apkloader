/*
 * open_wrapper.c: Darwin open/fopen/lseek/read/pread/mmap wrappers,
 * bundle path translation and multi-component case-insensitive lookup.
 */

#include "libc_wrapper.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_bundle_root[512];

void oh2_libc_wrapper_set_bundle_root(const char *root) {
    if (root && root[0]) {
        snprintf(g_bundle_root, sizeof(g_bundle_root), "%s", root);
        size_t len = strlen(g_bundle_root);
        while (len > 1 && g_bundle_root[len - 1] == '/') {
            g_bundle_root[--len] = '\0';
        }
    }
}

const char *oh2_libc_wrapper_get_bundle_root(void) {
    return g_bundle_root;
}

static void resolve_case_insensitive_path(const char *candidate, char *out_buf, size_t out_sz) {
    if (!candidate || !out_buf || out_sz == 0) return;
    struct stat st;
    if (stat(candidate, &st) == 0 || candidate[0] != '/') {
        snprintf(out_buf, out_sz, "%s", candidate);
        return;
    }

    char cur[1024];
    cur[0] = '\0';

    const char *p = candidate;
    while (*p == '/') p++;

    while (*p) {
        const char *slash = strchr(p, '/');
        size_t comp_len = slash ? (size_t)(slash - p) : strlen(p);
        char comp[256];
        if (comp_len >= sizeof(comp)) comp_len = sizeof(comp) - 1;
        memcpy(comp, p, comp_len);
        comp[comp_len] = '\0';

        if (comp_len > 0 && strcmp(comp, ".") != 0) {
            char next_try[1024];
            snprintf(next_try, sizeof(next_try), "%s/%s", cur[0] ? cur : "", comp);
            if (stat(next_try, &st) == 0) {
                snprintf(cur, sizeof(cur), "%s", next_try);
            } else {
                const char *dir_path = cur[0] ? cur : "/";
                DIR *d = opendir(dir_path);
                int found = 0;
                if (d) {
                    struct dirent *ent;
                    while ((ent = readdir(d)) != NULL) {
                        if (strcasecmp(ent->d_name, comp) == 0) {
                            snprintf(cur, sizeof(cur), "%s/%s",
                                     strcmp(dir_path, "/") == 0 ? "" : dir_path,
                                     ent->d_name);
                            found = 1;
                            break;
                        }
                    }
                    closedir(d);
                }
                if (!found) {
                    snprintf(cur, sizeof(cur), "%s/%s", cur[0] ? cur : "", comp);
                }
            }
        }

        if (!slash) break;
        p = slash + 1;
        while (*p == '/') p++;
    }

    snprintf(out_buf, out_sz, "%s", cur[0] ? cur : candidate);
}

int oh2_libc_wrapper_translate_path(const char *darwin_path, char *out_buf, size_t out_sz) {
    if (!darwin_path || !out_buf || out_sz == 0) return -1;

    char rewritten[1024];
    const char *sub = NULL;

    if (strncmp(darwin_path, "@executable_path/", 17) == 0) {
        sub = darwin_path + 17;
    } else if (strcmp(darwin_path, "@executable_path") == 0) {
        sub = "";
    } else if (strncmp(darwin_path, "/private/var/containers/Bundle/Application/", 43) == 0) {
        const char *after_uuid = strchr(darwin_path + 43, '/');
        if (after_uuid) {
            const char *after_app = strchr(after_uuid + 1, '/');
            sub = after_app ? (after_app + 1) : "";
        }
    } else if (strncmp(darwin_path, "/var/containers/Bundle/Application/", 35) == 0) {
        const char *after_uuid = strchr(darwin_path + 35, '/');
        if (after_uuid) {
            const char *after_app = strchr(after_uuid + 1, '/');
            sub = after_app ? (after_app + 1) : "";
        }
    } else if (strncmp(darwin_path, "/private/var/mobile/", 20) == 0) {
        sub = darwin_path + 20;
    } else if (strncmp(darwin_path, "/var/mobile/", 12) == 0) {
        sub = darwin_path + 12;
    }

    if (sub) {
        if (sub[0]) {
            snprintf(rewritten, sizeof(rewritten), "%s/%s", g_bundle_root, sub);
        } else {
            snprintf(rewritten, sizeof(rewritten), "%s", g_bundle_root);
        }
    } else {
        snprintf(rewritten, sizeof(rewritten), "%s", darwin_path);
    }

    resolve_case_insensitive_path(rewritten, out_buf, out_sz);
    return 0;
}

int oh2_translate_darwin_open_flags(int d_flags) {
    int l_flags = d_flags & O_ACCMODE;
    if (d_flags & 0x00000004) l_flags |= O_NONBLOCK;
    if (d_flags & 0x00000008) l_flags |= O_APPEND;
    if (d_flags & 0x00000080) l_flags |= O_SYNC;
    if (d_flags & 0x00000100) l_flags |= O_NOFOLLOW;
    if (d_flags & 0x00000200) l_flags |= O_CREAT;
    if (d_flags & 0x00000400) l_flags |= O_TRUNC;
    if (d_flags & 0x00000800) l_flags |= O_EXCL;
    if (d_flags & 0x00020000) l_flags |= O_NOCTTY;
    if (d_flags & 0x00100000) l_flags |= O_DIRECTORY;
    if (d_flags & 0x01000000) l_flags |= O_CLOEXEC;
    return l_flags;
}

static void ensure_parent_dirs(const char *path) {
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0775);
            *p = '/';
        }
    }
}

int oh2_darwin_open_impl(const char *path, int d_flags, char *darwin_sp) {
    if (!path) {
        errno = EINVAL;
        oh2_sync_darwin_errno();
        return -1;
    }
    char translated[1024];
    oh2_libc_wrapper_translate_path(path, translated, sizeof(translated));

    int l_flags = oh2_translate_darwin_open_flags(d_flags);
    mode_t mode = 0666;
    if ((d_flags & 0x00000200) && darwin_sp) {
        mode = (mode_t)(*(uint64_t *)darwin_sp);
    }
    int fd = open(translated, l_flags, mode);
    if (fd < 0 && (l_flags & O_CREAT) && errno == ENOENT) {
        ensure_parent_dirs(translated);
        fd = open(translated, l_flags, mode);
    }
    if (fd < 0) {
        oh2_sync_darwin_errno();
        return -1;
    }
    return fd;
}

FILE *oh2_darwin_fopen(const char *path, const char *mode) {
    if (!path || !mode) {
        errno = EINVAL;
        oh2_sync_darwin_errno();
        return NULL;
    }
    char translated[1024];
    oh2_libc_wrapper_translate_path(path, translated, sizeof(translated));
    FILE *fp = fopen(translated, mode);
    if (!fp && errno == ENOENT && (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+'))) {
        ensure_parent_dirs(translated);
        fp = fopen(translated, mode);
    }
    if (!fp) {
        oh2_sync_darwin_errno();
        return NULL;
    }
    return fp;
}

size_t oh2_darwin_fread(void *ptr, size_t size, size_t nmemb, FILE *stream) {
    if (!stream) return 0;
    return fread(ptr, size, nmemb, stream);
}

int oh2_darwin_fseek(FILE *stream, long offset, int whence) {
    int rc = fseek(stream, offset, whence);
    if (rc != 0) {
        oh2_sync_darwin_errno();
        return rc;
    }
    return 0;
}

int oh2_darwin_fclose(FILE *stream) {
    if (!stream) return EOF;
    int rc = fclose(stream);
    if (rc != 0) oh2_sync_darwin_errno();
    return rc;
}

int oh2_darwin_close(int fd) {
    int rc = close(fd);
    if (rc < 0) oh2_sync_darwin_errno();
    return rc;
}

void *oh2_darwin_malloc(size_t size) {
    /* iOS rounds small blocks up, and code can rely on the extra room. */
    if (size < 224) {
        size = 224;
    }
    if (size >= 0x4000ULL) {
        size_t align = (size >= 0x10000ULL && (size & 0x3fffULL) == 0) ? 0x10000ULL : 0x4000ULL;
        void *p = NULL;
        if (posix_memalign(&p, align, size) == 0 && p != NULL) {
            return p;
        }
    }
    return malloc(size ? size : 1);
}

