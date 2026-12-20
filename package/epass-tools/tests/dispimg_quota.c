/* Model a small data volume without allocating or filling a real device.
 * Keep the service's normal open, pwrite, fdatasync, rename and unlink. */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <sys/statvfs.h>
#undef _POSIX_C_SOURCE

static int quota_space(int fd, struct statvfs *fs);
#define fstatvfs(fd, fs) quota_space(fd, fs)
#include "epnfiles.c"
#undef fstatvfs

static uint64_t used_bytes(const char *path, uint64_t block, uint64_t metadata)
{
    DIR *dir = opendir(path);
    if (!dir) return 0;
    struct dirent *entry;
    uint64_t used = 0;
    while ((entry = readdir(dir))) {
        struct stat st;
        if (fstatat(dirfd(dir), entry->d_name, &st, 0) || !S_ISREG(st.st_mode)) continue;
        used += (st.st_size + block - 1) / block * block;
        if (st.st_size) used += metadata;
    }
    closedir(dir);
    return used;
}

static int quota_space(int fd, struct statvfs *fs)
{
    if (fstatvfs(fd, fs)) return -1;
    FILE *file = fopen("quota", "r");
    if (!file) return -1;
    unsigned long long limit, block, metadata;
    int count = fscanf(file, "%llu %llu %llu", &limit, &block, &metadata);
    fclose(file);
    if (count != 3) { errno = EIO; return -1; }
    uint64_t unit = block ? block : 1;
    uint64_t used = used_bytes("dispimg", unit, 0) + used_bytes(UPLOAD_DIR, unit, metadata);
    fs->f_bsize = fs->f_frsize = block;
    fs->f_bavail = limit > used ? (limit - used) / unit : 0;
    return 0;
}
