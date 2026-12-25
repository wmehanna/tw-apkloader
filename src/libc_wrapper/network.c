/*
 * The game always runs offline. Its network code only serves Apple's online
 * services and the Apple TV controller, which do not exist here, so every
 * call fails the way it does on a phone without a connection.
 */

#include "libc_wrapper.h"

#include <errno.h>

enum { DARWIN_EAI_NONAME = 8 };

static int offline(void) {
    errno = ENETDOWN;
    oh2_sync_darwin_errno();
    return -1;
}

static int offline_lookup(void) { return DARWIN_EAI_NONAME; }

static void nothing(void) {}

void oh2_register_network(void (*reg_fn)(const char *sym_name, void *addr)) {
    static const char *const calls[] = {
        "_socket", "_bind", "_connect", "_send", "_sendto", "_recvfrom",
        "_getsockname", "_getpeername", "_setsockopt",
    };
    for (size_t i = 0; i < sizeof(calls) / sizeof(calls[0]); ++i) reg_fn(calls[i], (void *)&offline);
    reg_fn("_getaddrinfo", (void *)&offline_lookup);
    reg_fn("_freeaddrinfo", (void *)&nothing);
}
