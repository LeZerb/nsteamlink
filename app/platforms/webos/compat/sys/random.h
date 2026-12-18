/* webOS compat: the NDK's glibc predates <sys/random.h>/getrandom() (2.25).
 * Only on the webOS include path (cmake/platform-webos.cmake); a toolchain
 * that has the real header keeps using it. Used by desktop/system.c. */
#pragma once
#if !defined(NSL_WEBOS_FORCE_RANDOM_SHIM) && defined(__has_include_next)
#if __has_include_next(<sys/random.h>)
#include_next <sys/random.h>
#define NSL_HAVE_SYSTEM_GETRANDOM 1
#endif
#endif

#ifndef NSL_HAVE_SYSTEM_GETRANDOM
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef GRND_NONBLOCK
#define GRND_NONBLOCK 0x0001
#endif
#ifndef GRND_RANDOM
#define GRND_RANDOM 0x0002
#endif
#if !defined(SYS_getrandom) && defined(__arm__)
#define SYS_getrandom 384 /* ARM EABI, Linux >= 3.17 */
#endif

/* Same contract as glibc: may return fewer bytes, -1 with errno on failure. */
static inline ssize_t nsl_webos_getrandom(void *buffer, size_t length, unsigned int flags) {
#ifdef SYS_getrandom
    long n = syscall(SYS_getrandom, buffer, length, flags);
    if (n >= 0 || errno != ENOSYS)
        return (ssize_t)n;
#endif
    /* Kernels before 3.17 (older TVs): the urandom device. */
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    ssize_t r = read(fd, buffer, length);
    int saved = errno;
    close(fd);
    errno = saved;
    return r;
}
#define getrandom nsl_webos_getrandom
#endif
