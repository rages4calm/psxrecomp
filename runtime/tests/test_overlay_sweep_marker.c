/* The mark "this folder of overlays was checked" of a read-only program folder.
 * An AppImage is mounted under a new name at every start: the mark must be found
 * again there, and not once the files have changed. Includes overlay_loader.c. */
#include "../src/overlay_loader.c"

#include <assert.h>
#if defined(_WIN32)
#include <direct.h>
#define make_dir(p) _mkdir(p)
static void set_time(const char *dir, time_t t) {
    const ULONGLONG ticks = (ULONGLONG)t * 10000000u + 116444736000000000u;
    const FILETIME time = { (DWORD)ticks, (DWORD)(ticks >> 32) };
    HANDLE h = CreateFileA(dir, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    assert(h != INVALID_HANDLE_VALUE && SetFileTime(h, NULL, NULL, &time));
    CloseHandle(h);
}
#else
#include <utime.h>
#define make_dir(p) mkdir((p), 0755)
static void set_time(const char *dir, time_t t) {
    const struct utimbuf times = { t, t };
    assert(utime(dir, &times) == 0);
}
#endif

static void marker_of(const char *mount, const char *tier, time_t files, char *out, size_t cap) {
    char dir[256];
    make_dir(mount);
    snprintf(s_cache_dir, sizeof s_cache_dir, "%s/cache", mount);
    make_dir(s_cache_dir);
    snprintf(dir, sizeof dir, "%s/%s", s_cache_dir, tier);
    make_dir(dir);
    set_time(dir, files);
    assert(abi_sweep_marker_path(dir, out, cap) == 1);
}

int main(void) {
    char first[900], again[900], other[900];
    overlay_loader_set_write_dir("data");
    marker_of("sweep_marker_mount_a", "gcc", 1000000000, first, sizeof first);
    marker_of("sweep_marker_mount_b", "gcc", 1000000000, again, sizeof again);
    assert(!strcmp(first, again));
    assert(!strncmp(first, "data/", 5));
    marker_of("sweep_marker_mount_b", "gcc", 1000000002, other, sizeof other);
    assert(strcmp(first, other));
    marker_of("sweep_marker_mount_b", "tcc", 1000000000, other, sizeof other);
    assert(strcmp(first, other));
    puts("overlay sweep marker: PASS");
    return 0;
}
