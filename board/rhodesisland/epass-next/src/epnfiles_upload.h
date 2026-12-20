/* epnfiles is single threaded. Keep each upload on the destination mount,
 * including when several bind mounts have the same st_dev. */
#pragma once

#include <sys/random.h>

#define UPLOAD_DIR ".epass-upload"
#define UPLOAD_PREFIX UPLOAD_DIR "-"
#ifndef UPLOAD_TIMEOUT
#define UPLOAD_TIMEOUT 120
#endif

struct upload {
    char *path;
    char part[sizeof("part-") + 16];
    int stage, file, parent;
    int64_t updated;
};
static struct upload uploads[16];
static bool staging_enabled;

static int64_t monotonic_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static bool hex_suffix(const char *name, const char *prefix, size_t minimum)
{
    size_t n = strlen(prefix);
    if (strncmp(name, prefix, n)) return false;
    size_t len = strlen(name + n);
    return len >= minimum && len <= 16 && strspn(name + n, "0123456789abcdef") == len;
}

static bool upload_path(const char *path)
{
    const char *slash = strrchr(path, '/');
    return staging_enabled && slash && hex_suffix(slash + 1, UPLOAD_PREFIX, 1);
}

static int mount_id(int fd)
{
    char path[64], line[128];
    snprintf(path, sizeof(path), "/proc/self/fdinfo/%d", fd);
    FILE *file = fopen(path, "re");
    if (!file) return -1;
    int id = -1;
    while (fgets(line, sizeof(line), file))
        if (sscanf(line, "mnt_id: %d", &id) == 1) break;
    fclose(file);
    return id;
}

static bool matches_fd(const struct stat *a, int fd)
{
    struct stat b;
    return !fstat(fd, &b) && a->st_dev == b.st_dev && a->st_ino == b.st_ino;
}

static bool same_directory(int a, int b)
{
    struct stat st;
    int id = mount_id(a);
    return id >= 0 && id == mount_id(b) && !fstat(a, &st) && matches_fd(&st, b);
}

static int open_stage(int root, bool create)
{
    if (create && mkdirat(root, UPLOAD_DIR, 0700) && errno != EEXIST) return -1;
    int fd = openat(root, UPLOAD_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    int id = mount_id(root);
    if (id < 0 || mount_id(fd) != id) {
        close(fd);
        errno = EXDEV;
        return -1;
    }
    return fd;
}

static void recover_uploads(int root)
{
    int fd = open_stage(root, false);
    if (fd < 0) return;
    DIR *dir = fdopendir(fd);
    if (!dir) { close(fd); return; }
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        const char *name = entry->d_name;
        struct stat st;
        if (!hex_suffix(name, "part-", 16) ||
            fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW) || !S_ISREG(st.st_mode)) continue;
        bool active = false;
        for (size_t i = 0; i < sizeof(uploads) / sizeof(*uploads); ++i)
            if (uploads[i].path && matches_fd(&st, uploads[i].file)) active = true;
        if (!active) unlinkat(fd, name, 0);
    }
    closedir(dir);
}

/* Refresh the list periodically for removable media. Look up the parent by
 * descriptor on creation, never by longest path prefix or device number. */
#ifdef EPASS_TEST_VOLUME
static int volume_root(int parent)
{
    char root_path[PATH_MAX], link[64], directory[PATH_MAX];
    if (!realpath(EPASS_TEST_VOLUME, root_path)) return -1;
    snprintf(link, sizeof(link), "/proc/self/fd/%d", parent);
    ssize_t len = readlink(link, directory, sizeof(directory) - 1);
    if (len < 0) return -1;
    directory[len] = 0;
    size_t n = strlen(root_path);
    if (strncmp(root_path, directory, n) || (directory[n] && directory[n] != '/')) {
        errno = EXDEV;
        return -1;
    }
    return open(root_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

static void scan_volumes(void)
{
    int fd = open(EPASS_TEST_VOLUME, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd >= 0) { recover_uploads(fd); close(fd); }
}
#else
static void decode_mount_path(char *path)
{
    char *out = path;
    while (*path) {
        if (*path == '\\' && strspn(path + 1, "01234567") >= 3) {
            *out++ = (char)((path[1] - '0') * 64 + (path[2] - '0') * 8 + path[3] - '0');
            path += 4;
        } else *out++ = *path++;
    }
    *out = 0;
}

static int find_volume(int wanted)
{
    static int known[128];
    static size_t known_count;
    int current[128];
    size_t count = 0;
    FILE *mounts = fopen("/proc/self/mountinfo", "re");
    if (!mounts) return -1;
    char *line = NULL;
    size_t capacity = 0;
    int result = -1;
    while (getline(&line, &capacity, mounts) >= 0) {
        int id, pos = 0;
        if (sscanf(line, "%d %*s %*s %*s %n", &id, &pos) != 1 || !pos) continue;
        char *path = line + pos, *end = strchr(path, ' ');
        if (!end || strncmp(end + 1, "rw,", 3)) continue;
        if (wanted >= 0) {
            if (id != wanted) continue;
        } else {
            if (count == sizeof(current) / sizeof(*current)) continue;
            current[count++] = id;
            size_t i = 0;
            while (i < known_count && known[i] != id) ++i;
            if (i < known_count) continue;
        }
        *end = 0;
        decode_mount_path(path);
        int root = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (root < 0) continue;
        if (mount_id(root) == id) {
            if (wanted >= 0) { result = root; break; }
            recover_uploads(root);
        }
        close(root);
    }
    if (wanted < 0 && !ferror(mounts)) {
        memcpy(known, current, count * sizeof(*known));
        known_count = count;
    }
    free(line);
    fclose(mounts);
    if (result < 0) errno = EXDEV;
    return result;
}

static int volume_root(int parent)
{
    int id = mount_id(parent);
    return id < 0 ? -1 : find_volume(id);
}

static void scan_volumes(void) { find_volume(-1); }
#endif

static bool is_stage_directory(int dir)
{
    if (!staging_enabled) return false;
    int root = volume_root(dir);
    if (root < 0) return false;
    int stage = same_directory(root, dir) ? open_stage(root, false) : -1;
    bool match = stage >= 0;
    if (match) close(stage);
    close(root);
    return match;
}

static struct upload *lookup_upload(const char *path)
{
    for (size_t i = 0; i < sizeof(uploads) / sizeof(*uploads); ++i) {
        struct upload *u = &uploads[i];
        if (path ? (u->path && !strcmp(u->path, path)) : !u->path) return u;
    }
    return NULL;
}

static int check_upload(struct upload *u)
{
    struct stat st;
    if (fstatat(u->stage, u->part, &st, AT_SYMLINK_NOFOLLOW) ||
        !S_ISREG(st.st_mode) || !matches_fd(&st, u->file)) return ESTALE;
    return 0;
}

static void release_upload(struct upload *u)
{
    close(u->file);
    close(u->stage);
    close(u->parent);
    free(u->path);
    u->path = NULL;
}

static int cancel_upload(struct upload *u)
{
    int error = check_upload(u);
    if (!error && unlinkat(u->stage, u->part, 0)) error = errno;
    release_upload(u);
    return error;
}

static void expire_uploads(bool all)
{
    int64_t now = monotonic_ms();
    for (size_t i = 0; i < sizeof(uploads) / sizeof(*uploads); ++i) {
        struct upload *u = &uploads[i];
        if (u->path && (all || now - u->updated >= UPLOAD_TIMEOUT * 1000))
            cancel_upload(u);
    }
}

static int open_parent(const char *path)
{
    char parent[PATH_MAX];
    size_t n = (size_t)(strrchr(path, '/') - path) + 1;
    if (n >= sizeof(parent)) { errno = ENAMETOOLONG; return -1; }
    memcpy(parent, path, n);
    parent[n] = 0;
    return open(parent, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
}

static int create_upload(const char *path)
{
    struct stat existing;
    if (lookup_upload(path) || !lstat(path, &existing)) return EEXIST;
    if (errno != ENOENT) return errno;
    struct upload *u = lookup_upload(NULL);
    if (!u) return ENOSPC;
    int parent = open_parent(path);
    if (parent < 0) return errno;
    int root = volume_root(parent);
    int stage = root < 0 ? -1 : open_stage(root, true);
    int error = errno;
    if (root >= 0) close(root);
    if (stage < 0) { close(parent); return error; }
    char *key = strdup(path);
    if (!key) { close(parent); close(stage); return ENOMEM; }
    for (int i = 0; i < 8; ++i) {
        unsigned long long random;
        ssize_t n = getrandom(&random, sizeof(random), 0);
        if (n < 0 && errno == EINTR) { --i; continue; }
        if (n != sizeof(random)) { error = n < 0 ? errno : EIO; break; }
        snprintf(u->part, sizeof(u->part), "part-%016llx", random);
        int fd = openat(stage, u->part, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd >= 0) {
            u->path = key;
            u->parent = parent;
            u->stage = stage;
            u->file = fd;
            u->updated = monotonic_ms();
            return 0;
        }
        error = errno;
        if (error != EEXIST) break;
    }
    free(key);
    close(parent);
    close(stage);
    return error;
}

static int commit_upload(struct upload *u, const char *target)
{
    const char *name = strrchr(target, '/');
    size_t prefix = (size_t)(strrchr(u->path, '/') - u->path) + 1;
    if (!name || !name[1] || (size_t)(name - target) + 1 != prefix ||
        memcmp(u->path, target, prefix) || lookup_upload(target)) return EINVAL;
    int dir = open_parent(target);
    if (dir < 0) return errno;
    int error = same_directory(u->parent, dir) ? check_upload(u) : ESTALE;
    if (!error && renameat(u->stage, u->part, dir, name + 1)) error = errno;
    close(dir);
    if (!error) release_upload(u);
    return error;
}
