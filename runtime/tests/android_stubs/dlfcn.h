/* What host_android.h takes from this header, for test_host_android.c. */
#pragma once
typedef struct { const char *dli_fname; } Dl_info;
static inline int dladdr(const void *where, Dl_info *info) { (void)where; (void)info; return 0; }
