/* A system without hard links, as Android is for every app. */
#include <errno.h>

int psx_test_refused_link(const char *from, const char *to) {
    (void)from; (void)to;
    errno = EPERM;
    return -1;
}
