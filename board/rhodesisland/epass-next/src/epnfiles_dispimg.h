/* /dispimg is a bind mount of the persistent data volume. Check the
 * resolved parent, so an alias and a direct request see the same floor. */
#pragma once

#ifndef EPASS_DISPIMG_PATH
#define EPASS_DISPIMG_PATH "/dispimg"
#endif
#define DISPIMG_RESERVE (5u << 20)

static bool dispimg_parent(const char *path)
{
    static const char *const roots[] = {EPASS_DISPIMG_PATH, "/overlay/persist/dispimg"};
    for (size_t i = 0; i < sizeof(roots) / sizeof(*roots); ++i) {
        size_t n = strlen(roots[i]);
        if (!strncmp(roots[i], path, n) && (!path[n] || path[n] == '/')) return true;
    }
    return false;
}

static int volume_capacity(int fd, uint64_t *available, uint64_t *block)
{
    struct statvfs fs;
    if (fstatvfs(fd, &fs)) return errno;
    if (fs.f_flag & ST_RDONLY) return EROFS;
    *block = fs.f_frsize ? fs.f_frsize : fs.f_bsize;
    if (!*block || fs.f_bavail > INT64_MAX / *block) return EOVERFLOW;
    *available = fs.f_bavail * *block;
    return 0;
}

/* Sequential frames may share the last allocated block. Count a gap
 * in full and charge every touched block for a random-access write,
 * which could fill a hole. Never credit a future replacement's bytes. */
static int dispimg_growth(int fd, uint64_t size, uint64_t offset, uint64_t end)
{
    uint64_t available, block;
    int error = volume_capacity(fd, &available, &block);
    if (error) return error;
    uint64_t before = offset < size ? offset / block : size / block + !!(size % block);
    uint64_t after = end / block + !!(end % block);
    if (available < DISPIMG_RESERVE ||
        (after > before && after - before > (available - DISPIMG_RESERVE) / block)) return ENOSPC;
    return 0;
}

static int dispimg_space(int fd, uint64_t bytes)
{
    return dispimg_growth(fd, 0, 0, bytes);
}
