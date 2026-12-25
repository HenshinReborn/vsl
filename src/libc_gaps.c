/*
 * POSIX calls that Rust's standard library refers to and the Vita's C library doesn't have.
 * The tunnel never gets to them; they only have to exist for the linker.
 */
#include <errno.h>

#define MISSING(name)     \
    int name(void) {      \
        errno = ENOSYS;   \
        return -1;        \
    }

MISSING(lchown)
MISSING(fchown)
MISSING(mkfifo)
MISSING(symlink)
MISSING(readlink)
MISSING(getppid)
MISSING(dup2)
