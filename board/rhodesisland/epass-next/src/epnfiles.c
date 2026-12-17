#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/stat.h>
#include <sys/syscall.h>
#include <sys/random.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef EPASS_OPERATOR_CATALOG
#include <epass_operator_client.h>
#endif

#define FRAME 12288
#define HEADER 32
#define DATA (FRAME - HEADER)
#define INFO_DATA (1948 - HEADER)
#define ENVELOPE 8
#define MAGIC 0x31534645u
#define BMC_FILES_DEVICE "/dev/epass-bmc-files"
#ifndef EPASS_ASSETS_PATH
#define EPASS_ASSETS_PATH "/assets"
#endif
#ifndef EPASSCTL_PATH
#define EPASSCTL_PATH "/usr/bin/epassctl"
#endif
#ifndef EPASS_APP_PATH
#define EPASS_APP_PATH "/run/epass-packages/live/drm_app/app_720"
#endif

enum { FS_STAT = 1, FS_READ, FS_WRITE, FS_LIST, FS_MKDIR, FS_REMOVE, FS_RENAME, FS_TRUNCATE,
       FS_DEVINFO, FS_RELOAD_ASSETS, FS_CREATE_EXCL, FS_OPERATOR_CATALOG = 12, FS_OPERATOR_THUMBNAIL = 13,
       FS_MATERIAL_CAPACITY = 14, FS_OPERATOR_MANAGE = 15, FS_POWER = 16, FS_PACKAGE_MANAGE = 17,
       FS_WIFI_DISPLAY = 18, FS_SETTINGS = 19 };
#ifndef MENU_SOCKET
#define MENU_SOCKET "/tmp/epass_drm_app.sock"
#endif

static int menu_settings(const uint8_t *change, size_t length, uint8_t *values)
{
    if (length && length != 2) return EINVAL;
    uint8_t request[6] = {23, 0, 0, 0, 255, 0}, reply[12];
    if (length) memcpy(request + 4, change, 2);
    struct sockaddr_un address = {.sun_family = AF_UNIX, .sun_path = MENU_SOCKET};
    struct timeval timeout = {.tv_sec = 2};
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) return errno;
    int error = 0;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) ||
        connect(fd, (struct sockaddr *)&address, sizeof(address)) ||
        send(fd, request, sizeof(request), MSG_NOSIGNAL) != sizeof(request)) {
        error = errno ? errno : EIO;
    } else {
        ssize_t n = recv(fd, reply, sizeof(reply), MSG_TRUNC);
        if (n < 0) error = errno;
        else if (n != sizeof(reply) || memcmp(reply, "\0\0\0\0", 4)) error = EIO;
        else memcpy(values, reply + 4, 8);
    }
    close(fd);
    return error;
}
static volatile sig_atomic_t stopped;
static bool stdio_mode;

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t get64(const uint8_t *p) { return get32(p) | (uint64_t)get32(p + 4) << 32; }
static void put32(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) p[i] = value >> (i * 8);
}
static void put64(uint8_t *p, uint64_t value) { put32(p, value); put32(p + 4, value >> 32); }

static int read_text(const char *path, char *value, size_t capacity)
{
    value[0] = 0;
    FILE *file = fopen(path, "r");
    if (!file) return 0;
    size_t n = fread(value, 1, capacity - 1, file);
    value[n] = 0;
    bool overflow = fgetc(file) != EOF;
    fclose(file);
    return overflow ? EMSGSIZE : 0;
}

static int sd_mount_device(dev_t *device, bool *mounted)
{
    FILE *file = fopen("/proc/self/mountinfo", "r");
    if (!file) return errno;
    char line[2048], mount[256], source[256];
    *mounted = false;
    while (fgets(line, sizeof(line), file)) {
        unsigned major_id, minor_id;
        char *sep = strstr(line, " - ");
        if (sep && sscanf(line, "%*s %*s %u:%u %*s %255s", &major_id, &minor_id, mount) == 3 &&
            !strcmp(mount, "/sd") && sscanf(sep + 3, "%*s %255s", source) == 1 &&
            !strncmp(source, "/dev/mmcblk", 11)) {
            *device = makedev(major_id, minor_id);
            *mounted = true;
            break;
        }
    }
    int error = ferror(file) ? EIO : 0;
    fclose(file);
    return error;
}

static bool sd_mounted(void)
{
    dev_t device;
    bool mounted;
    return !sd_mount_device(&device, &mounted) && mounted;
}

static int json_string(uint8_t *out, size_t *used, const char *value)
{
    if (*used >= INFO_DATA) return EMSGSIZE;
    out[(*used)++] = '"';
    for (const unsigned char *p = (const unsigned char *)value; *p; ++p) {
        char escaped[7];
        size_t n = 1;
        escaped[0] = *p;
        if (*p == '"' || *p == '\\') { escaped[0] = '\\'; escaped[1] = *p; n = 2; }
        else if (*p < 32) { snprintf(escaped, sizeof(escaped), "\\u%04x", *p); n = 6; }
        if (n > INFO_DATA - *used) return EMSGSIZE;
        memcpy(out + *used, escaped, n); *used += n;
    }
    if (*used >= INFO_DATA) return EMSGSIZE;
    out[(*used)++] = '"';
    return 0;
}

static int fixed_command(const char *path, char *const argv[], char *output, size_t capacity)
{
    int channel[2] = {-1, -1};
    if (output && pipe(channel)) return errno;
    pid_t pid = fork();
    if (pid < 0) {
        int error = errno;
        if (output) { close(channel[0]); close(channel[1]); }
        return error;
    }
    if (!pid) {
        int null = open("/dev/null", O_RDWR);
        if (null < 0) _exit(126);
        dup2(null, STDIN_FILENO); dup2(null, STDERR_FILENO);
        dup2(output ? channel[1] : null, STDOUT_FILENO);
        if (output) { close(channel[0]); close(channel[1]); }
        if (null > STDERR_FILENO) close(null);
        execv(path, argv);
        _exit(errno == ENOENT ? 127 : 126);
    }
    size_t used = 0;
    if (output) {
        output[0] = 0;
        close(channel[1]);
        fcntl(channel[0], F_SETFL, O_NONBLOCK);
    }
    int status, error = 0;
    bool exited = false;
    for (unsigned i = 0;; ++i) {
        if (output) for (;;) {
            char scratch[256];
            ssize_t n = read(channel[0], scratch, sizeof(scratch));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            if ((size_t)n >= capacity - used) { error = EMSGSIZE; break; }
            memcpy(output + used, scratch, n); used += n; output[used] = 0;
        }
        if (error || exited) break;
        pid_t result = waitpid(pid, &status, WNOHANG);
        if (result == pid) { exited = true; continue; }
        if (result < 0 && errno != EINTR) { error = errno; break; }
        if (i >= 300) { error = ETIMEDOUT; break; }
        struct timespec delay = {.tv_nsec = 10000000};
        nanosleep(&delay, NULL);
    }
    if (!exited) {
        kill(pid, SIGKILL);
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    }
    if (output) close(channel[0]);
    if (error) return error;
    if (WIFEXITED(status) && WEXITSTATUS(status) == 127) return ENOENT;
    return WIFEXITED(status) && !WEXITSTATUS(status) ? 0 : EIO;
}

static int device_info(uint8_t *out, size_t *length)
{
    const char *keys[] = {"model", "kernel", "rootfs", "app", "platform", "arch", "sd_mounted",
        "nand_total_bytes", "nand_free_bytes", "sd_total_bytes", "sd_free_bytes"};
    char model[128], rootfs[768], app[256], platform[64], numbers[4][32];
    struct utsname system = {0};
    struct statvfs fs;
    bool sd = sd_mounted();
    if (read_text("/proc/device-tree/model", model, sizeof(model)) ||
        read_text("/proc/device-tree/srgn,platform", platform, sizeof(platform)) ||
        read_text("/etc/os-release", rootfs, sizeof(rootfs))) return EMSGSIZE;
    char *const version_argv[] = {EPASS_APP_PATH, "version", NULL};
    int app_error = fixed_command(EPASS_APP_PATH, version_argv, app, sizeof(app));
    if (app_error == EMSGSIZE) return app_error;
    if (app_error) app[0] = 0;
    size_t app_length = strlen(app);
    while (app_length && (app[app_length - 1] == '\n' || app[app_length - 1] == '\r' ||
                         app[app_length - 1] == ' ' || app[app_length - 1] == '\t')) app[--app_length] = 0;
    uint64_t sizes[4] = {0};
    if (!statvfs("/", &fs)) {
        sizes[0] = (uint64_t)fs.f_blocks * fs.f_frsize;
        sizes[1] = (uint64_t)fs.f_bavail * fs.f_frsize;
    }
    if (sd && !statvfs("/sd", &fs)) {
        sizes[2] = (uint64_t)fs.f_blocks * fs.f_frsize;
        sizes[3] = (uint64_t)fs.f_bavail * fs.f_frsize;
    }
    for (unsigned i = 0; i < 4; ++i) snprintf(numbers[i], sizeof(numbers[i]), "%llu", (unsigned long long)sizes[i]);
    const char *values[] = {model, uname(&system) ? "" : system.release, rootfs, app, platform, system.machine,
        sd ? "1" : "0", numbers[0], numbers[1], numbers[2], numbers[3]};
    size_t used = 0;
    out[used++] = '{';
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        if (used >= INFO_DATA) return EMSGSIZE;
        if (i) out[used++] = ',';
        int err = json_string(out, &used, keys[i]);
        if (err || used >= INFO_DATA) return EMSGSIZE;
        out[used++] = ':';
        if ((err = json_string(out, &used, values[i]))) return err;
    }
    if (used >= INFO_DATA) return EMSGSIZE;
    out[used++] = '}';
    *length = used;
    return 0;
}

static int reload_assets(void)
{
    char *const argv[] = {"epassctl", "prts", "reload_assets", NULL};
    return fixed_command(EPASSCTL_PATH, argv, NULL, 0);
}

static int storage_space(const char *path, const dev_t *device, char *json, size_t capacity)
{
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return errno;
    struct stat st;
    struct statvfs fs;
    int error = 0;
    if (fstat(fd, &st) || fstatvfs(fd, &fs)) error = errno;
    else if (device && st.st_dev != *device) error = ESTALE;
    close(fd);
    if (error) return error;
    if (fs.f_flag & ST_RDONLY) return EROFS;
    uint64_t block = fs.f_frsize ? fs.f_frsize : fs.f_bsize;
    if (!block || fs.f_bavail > INT64_MAX / block) return EOVERFLOW;
    int n = snprintf(json, capacity, "{\"availableBytes\":%llu,\"blockBytes\":%llu}",
                     (unsigned long long)(fs.f_bavail * block), (unsigned long long)block);
    return n < 0 || (size_t)n >= capacity ? EMSGSIZE : 0;
}

static int material_capacity(uint8_t *out, size_t *length)
{
    char nand[96], sd[96] = "null";
    dev_t device;
    bool mounted;
    int error = storage_space(EPASS_ASSETS_PATH, NULL, nand, sizeof(nand));
    if (!error) error = sd_mount_device(&device, &mounted);
    if (!error && mounted) error = storage_space("/sd", &device, sd, sizeof(sd));
    if (error) return error;
    int n = snprintf((char *)out, INFO_DATA, "{\"nand\":%s,\"sd\":%s}", nand, sd);
    if (n < 0 || (size_t)n >= INFO_DATA) return EMSGSIZE;
    *length = (size_t)n;
    return 0;
}

#define STAGING ".epass-upload"
#ifndef UPLOAD_TIMEOUT
#define UPLOAD_TIMEOUT 120
#endif

struct upload {
    char path[PATH_MAX], name[32];
    int dir, fd;
    time_t active;
};
static struct upload uploads[16];

/* renameat cannot cross bind mounts even when st_dev matches. */
static struct volume {
    const char *root;
    uint64_t mount;
} volumes[] = {
#ifdef EPASS_TEST_VOLUME
    {EPASS_TEST_VOLUME, 0},
#else
    {"/", 0}, {"/root", 0}, {"/assets", 0}, {"/dispimg", 0}, {"/app", 0},
    {"/overlay", 0}, {"/tmp", 0}, {"/run", 0}, {"/sd", 0},
#endif
};

static time_t upload_time(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec;
}

static uint64_t mount_id_at(int fd, const char *path)
{
    struct statx st;
    unsigned mask = STATX_MNT_ID;
#ifdef STATX_MNT_ID_UNIQUE
    mask |= STATX_MNT_ID_UNIQUE;
#endif
    if (syscall(SYS_statx, fd, path, 0, mask | STATX_TYPE, &st) ||
        !(st.stx_mask & mask) || !S_ISDIR(st.stx_mode)) return 0;
    return st.stx_mnt_id;
}

static bool hex_name(const char *name, const char *prefix, size_t min, size_t max)
{
    size_t n = strlen(prefix);
    if (strncmp(name, prefix, n)) return false;
    size_t digits = strspn(name + n, "0123456789abcdef");
    return digits >= min && digits <= max && !name[n + digits];
}

static int stage_dir(const struct volume *v, bool create)
{
    int base = open(v->root, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (base < 0) return -1;
    int dir = -1;
    if (mount_id_at(base, ".") != v->mount) errno = ESTALE;
    else if (!create || !mkdirat(base, STAGING, 0700) || errno == EEXIST)
        dir = openat(base, STAGING, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir >= 0 && mount_id_at(dir, ".") != v->mount) {
        close(dir);
        dir = -1;
        errno = EXDEV;
    }
    int saved = errno;
    close(base);
    errno = saved;
    return dir;
}

static void sweep_volume(struct volume *v)
{
    uint64_t id = mount_id_at(AT_FDCWD, v->root);
    if (v != volumes && id == volumes[0].mount) id = 0;
    if (id == v->mount) return;
    v->mount = id;
    if (!id) return;
    int fd = stage_dir(v, false);
    if (fd < 0) return;
    DIR *dir = fdopendir(fd);
    if (!dir) { close(fd); return; }
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        struct stat st;
        const char *name = entry->d_name;
        if (hex_name(name, "part-", 16, 16) &&
            !fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW) && S_ISREG(st.st_mode))
            unlinkat(fd, name, 0);
    }
    closedir(dir);
}

static int begin_upload(struct upload *u, const char *path, const char *slash)
{
    char parent[PATH_MAX];
    size_t len = slash - path + 1;
    memcpy(parent, path, len);
    parent[len] = 0;
    uint64_t id = mount_id_at(AT_FDCWD, parent);
    if (!id) return ENOENT;
    struct volume *v;
    for (v = volumes; v < volumes + sizeof(volumes)/sizeof(*volumes); ++v) {
        sweep_volume(v);
        if (v->mount == id) break;
    }
    if (v == volumes + sizeof(volumes)/sizeof(*volumes)) return EXDEV;
    if (!strncmp(parent, "/sd/", 4) && id == volumes[0].mount) return ENODEV;
    unsigned long long token;
    if (getrandom(&token, sizeof(token), 0) != sizeof(token)) return EIO;
    snprintf(u->name, sizeof(u->name), "part-%016llx", token);
    u->dir = stage_dir(v, true);
    if (u->dir < 0) return errno;
    u->fd = openat(u->dir, u->name, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (u->fd < 0) {
        int error = errno;
        close(u->dir);
        return error;
    }
    strcpy(u->path, path);
    u->active = upload_time();
    return 0;
}

static int finish_upload(struct upload *u, const char *target)
{
    struct stat opened, named;
    int error = 0;
    if (fstat(u->fd, &opened) || fstatat(u->dir, u->name, &named, AT_SYMLINK_NOFOLLOW))
        error = errno;
    else if (opened.st_dev != named.st_dev || opened.st_ino != named.st_ino)
        error = ESTALE;
    else if (target) {
        if (renameat(u->dir, u->name, AT_FDCWD, target)) return errno;
    } else if (unlinkat(u->dir, u->name, 0)) error = errno;
    close(u->fd);
    close(u->dir);
    u->path[0] = 0;
    return error;
}

static void maintain_uploads(bool shutdown)
{
#ifndef EPASS_TEST_VOLUME
    if (stdio_mode) return;
#endif
    static time_t next;
    time_t now = upload_time();
    if (!shutdown && now < next) return;
    next = now + (stdio_mode ? 0 : 10);
    for (size_t i = 0; i < sizeof(uploads)/sizeof(*uploads); ++i) {
        struct upload *u = &uploads[i];
        if (*u->path && (shutdown || now - u->active >= UPLOAD_TIMEOUT))
            finish_upload(u, NULL);
    }
    if (!shutdown)
        for (size_t i = 0; i < sizeof(volumes)/sizeof(*volumes); ++i)
            sweep_volume(&volumes[i]);
}

static bool is_stage_dir(int parent)
{
    struct stat here, root, child;
    if (fstatat(parent, STAGING, &child, AT_SYMLINK_NOFOLLOW) || !S_ISDIR(child.st_mode) ||
        fstat(parent, &here)) return false;
    for (size_t i = 0; i < sizeof(volumes)/sizeof(*volumes); ++i) {
        if (volumes[i].mount && !stat(volumes[i].root, &root) &&
            here.st_dev == root.st_dev && here.st_ino == root.st_ino) return true;
    }
    return false;
}

static int directory(const char *path, uint64_t offset, uint32_t limit, uint8_t *out,
                     size_t *length, uint64_t *next)
{
    DIR *dir = opendir(path);
    if (!dir) return errno;
    uint64_t index = 0;
    int error = 0;
    *length = 0;
    *next = offset;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) { error = errno; break; }
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (!strcmp(entry->d_name, STAGING) && is_stage_dir(dirfd(dir))) continue;
        if (index++ < offset) continue;
        size_t n = strlen(entry->d_name);
        if (n + 2 > limit - *length) {
            if (!*length) error = EMSGSIZE;
            break;
        }
        out[*length] = n;
        out[*length + 1] = n >> 8;
        memcpy(out + *length + 2, entry->d_name, n);
        *length += n + 2;
        *next = index;
    }
    closedir(dir);
    return error;
}

static size_t execute(const uint8_t *input, size_t length, uint8_t *out)
{
    memset(out, 0, HEADER);
    put32(out, MAGIC);
    out[4] = 1;
    if (length < HEADER) { put32(out + 12, EINVAL); return HEADER; }
    memcpy(out + 6, input + 6, 6);
    uint32_t path_length = get32(input + 28), count = get32(input + 24);
    uint64_t offset = get64(input + 16), next = offset;
    unsigned op = input[6] | (unsigned)input[7] << 8;
    int error = EINVAL;
    size_t result_length = 0;
    uint32_t result_count = 0;
    if (length > FRAME || get32(input) != MAGIC || input[4] != 1 || input[5] ||
        !get32(input + 8) || get32(input + 12) || !path_length || path_length > DATA ||
        path_length > length - HEADER || memchr(input + HEADER, 0, path_length) ||
        offset > INT64_MAX) goto done;
    static char path[PATH_MAX], target[PATH_MAX];
    if (path_length >= sizeof(path)) { error = ENAMETOOLONG; goto done; }
    memcpy(path, input + HEADER, path_length);
    path[path_length] = 0;
    const uint8_t *data = input + HEADER + path_length;
    size_t data_length = length - HEADER - path_length;
    if (op == FS_WRITE || op == FS_RENAME || op == FS_OPERATOR_MANAGE || op == FS_PACKAGE_MANAGE || op == FS_SETTINGS) {
        if (count != data_length) goto done;
    } else if (data_length) goto done;
    if (op == FS_READ || op == FS_LIST) {
        if (!count || count > DATA) goto done;
    } else if (count && !data_length) goto done;
    error = 0;
    int fd;
    struct stat status;
    struct upload *upload = NULL;
    const char *slash = strrchr(path, '/');
    if (slash && hex_name(slash + 1, STAGING "-", 1, 16)) {
#ifndef EPASS_TEST_VOLUME
        if (stdio_mode) { error = ENOTSUP; goto done; }
#endif
        struct upload *free_slot = NULL;
        for (size_t i = 0; i < sizeof(uploads)/sizeof(*uploads); ++i) {
            if (!uploads[i].path[0]) free_slot = &uploads[i];
            else if (!strcmp(uploads[i].path, path)) { upload = &uploads[i]; break; }
        }
        if (op == FS_CREATE_EXCL) {
            if (offset || path[0] != '/') error = EINVAL;
            else if (upload || !lstat(path, &status)) error = EEXIST;
            else if (errno != ENOENT) error = errno;
            else error = free_slot ? begin_upload(free_slot, path, slash) : EBUSY;
            goto done;
        }
        /* A late chunk must never recreate an expired upload in the user directory. */
        if (!upload && (op == FS_WRITE || op == FS_TRUNCATE)) { error = ENOENT; goto done; }
        if (upload) upload->active = upload_time();
    }
    switch (op) {
    case FS_SETTINGS:
        if (strcmp(path, "/") || offset) { error = EINVAL; break; }
        error = menu_settings(data, data_length, out + HEADER);
        if (!error) result_count = result_length = 8;
        break;
#ifdef EPASS_OPERATOR_CATALOG
    case FS_PACKAGE_MANAGE:
    case FS_OPERATOR_MANAGE:
        if (strcmp(path, "/") || offset || !data_length || data_length >= INFO_DATA ||
            memchr(data, 0, data_length)) { error=EINVAL; break; }
        memcpy(target, data, data_length);
        target[data_length]=0;
        error=epass_operator_query(op == FS_PACKAGE_MANAGE ? 3 : 2,target,(char *)out+HEADER,INFO_DATA);
        if (!error) result_count=result_length=strlen((char *)out+HEADER);
        break;
    case FS_OPERATOR_CATALOG:
    case FS_OPERATOR_THUMBNAIL:
        if (offset) { error = EINVAL; break; }
        error = epass_operator_query(op == FS_OPERATOR_THUMBNAIL, path, (char *)out + HEADER, INFO_DATA);
        if (!error) result_count = result_length = strlen((char *)out + HEADER);
        break;
#endif
    case FS_WIFI_DISPLAY: {
        if (strcmp(path, "/") || offset || stdio_mode) { error = EINVAL; break; }
        if (access("/usr/bin/epass-remote-disp", X_OK)) { error = errno; break; }
        char *const argv[] = {"epassctl", "app", "exit", "6", NULL};
        error = fixed_command(EPASSCTL_PATH, argv, NULL, 0);
        break;
    }
    case FS_POWER:
        if (strcmp(path,"/poweroff") || offset || stdio_mode) { error=EINVAL; break; }
        break;
    case FS_DEVINFO:
    case FS_RELOAD_ASSETS:
        if (strcmp(path, "/") || offset) { error = EINVAL; break; }
        if (op == FS_DEVINFO) {
            error = device_info(out + HEADER, &result_length);
            if (!error) result_count = result_length;
            else result_length = 0;
        } else error = reload_assets();
        break;
    case FS_MATERIAL_CAPACITY:
        if (strcmp(path, "/") || offset) { error = EINVAL; break; }
        error = material_capacity(out + HEADER, &result_length);
        if (!error) result_count = result_length;
        break;
    case FS_STAT:
        if (upload ? fstat(upload->fd, &status) : lstat(path, &status)) { error = errno; break; }
        put64(out + HEADER, status.st_size);
        put64(out + HEADER + 8, status.st_mtime);
        put32(out + HEADER + 16, status.st_mode);
        result_length = result_count = 20;
        break;
    case FS_READ:
        fd = upload ? dup(upload->fd) : open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) { error = errno; break; }
        if (fstat(fd, &status)) error = errno;
        else if (!S_ISREG(status.st_mode)) error = EINVAL;
        else {
            ssize_t n;
            do { n = pread(fd, out + HEADER, count, (off_t)offset); } while (n < 0 && errno == EINTR);
            if (n < 0) error = errno;
            else { result_length = result_count = n; next += n; }
        }
        close(fd);
        break;
    case FS_WRITE:
    case FS_TRUNCATE:
        if (op == FS_WRITE && count > INT64_MAX - offset) { error = EFBIG; break; }
        fd = upload ? dup(upload->fd) :
            open(path, O_WRONLY | O_CREAT | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW, 0666);
        if (fd < 0) { error = errno; break; }
        if (fstat(fd, &status)) error = errno;
        else if (!S_ISREG(status.st_mode)) error = EINVAL;
        else if (op == FS_TRUNCATE) {
            if (ftruncate(fd, (off_t)offset)) error = errno;
        } else {
            while (result_count < count) {
                ssize_t n = pwrite(fd, data + result_count, count - result_count,
                                   (off_t)(offset + result_count));
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) { error = n < 0 ? errno : EIO; break; }
                result_count += n;
            }
            next += result_count;
        }
        if (!error && fdatasync(fd)) error = errno;
        if (close(fd) && !error) error = errno;
        break;
    case FS_LIST:
        error = directory(path, offset, count, out + HEADER, &result_length, &next);
        result_count = result_length;
        break;
    case FS_MKDIR:
        if (mkdir(path, 0777)) error = errno;
        break;
    case FS_CREATE_EXCL:
        if (offset) { error = EINVAL; break; }
        fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd < 0) error = errno;
        else close(fd);
        break;
    case FS_REMOVE:
        if (upload) error = finish_upload(upload, NULL);
        else if (remove(path)) error = errno;
        break;
    case FS_RENAME:
        if (!data_length || memchr(data, 0, data_length)) { error = EINVAL; break; }
        if (data_length >= sizeof(target)) { error = ENAMETOOLONG; break; }
        memcpy(target, data, data_length);
        target[data_length] = 0;
        if (upload) {
            size_t dir = slash - path + 1;
            if (strncmp(path, target, dir) || !target[dir] || strchr(target + dir, '/'))
                error = EINVAL;
            else error = finish_upload(upload, target);
        } else if (rename(path, target)) error = errno;
        break;
    default:
        error = ENOSYS;
    }
done:
    put32(out + 12, error);
    put64(out + 16, next);
    put32(out + 24, result_count);
    return HEADER + result_length;
}

static void stop(int signal_number) { (void)signal_number; stopped = 1; }

static int exact_read(int fd, void *buffer, size_t length)
{
    uint8_t *p = buffer;
    while (length) {
        ssize_t n = read(fd, p, length);
        if (n < 0 && errno == EINTR && !stopped) continue;
        if (n <= 0) return -1;
        p += n; length -= n;
    }
    return 0;
}

static int exact_write(int fd, const void *buffer, size_t length)
{
    const uint8_t *p = buffer;
    while (length) {
        ssize_t n = write(fd, p, length);
        if (n < 0 && errno == EINTR && !stopped) continue;
        if (n <= 0) return -1;
        p += n; length -= n;
    }
    return 0;
}

static void close_channel(int *channel)
{
    if (*channel >= 0) close(*channel);
    *channel = -1;
}

static void wait_after_error(int error)
{
    bool retry = error == EBADMSG || error == EPROTO || error == ESTALE ||
                 error == EAGAIN || error == EINTR;
    struct timespec delay = {.tv_nsec = retry ? 200000 : 100000000};
    nanosleep(&delay, NULL);
}

int main(int argc, char **argv)
{
    stdio_mode = argc == 2 && !strcmp(argv[1], "--stdio");
    if (argc != 1 && !stdio_mode) { fprintf(stderr, "用法：epnfiles [--stdio]\n"); return 2; }
    signal(SIGINT, stop); signal(SIGTERM, stop); signal(SIGPIPE, SIG_IGN);
    int singleton = -1;
    if (!stdio_mode) {
        singleton = open("/var/run/epnfiles.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (singleton < 0 || flock(singleton, LOCK_EX | LOCK_NB)) { perror("epnfiles lock"); return 1; }
    }
    static uint8_t input[FRAME + ENVELOPE], cached_input[FRAME + ENVELOPE];
    static uint8_t output[FRAME + ENVELOPE];
    uint8_t prefix[4];
    size_t cached_length = 0, output_length = 0;
    unsigned failures = 0;
    enum { fast_polls = 32, network_polls = 64 };
    unsigned active_polls = 0;
    int channel = -1;
    while (!stopped) {
        if (!stdio_mode) maintain_uploads(false);
        ssize_t n;
        if (stdio_mode) {
            if (exact_read(0, prefix, 4)) break;
            n = get32(prefix);
            if (n < ENVELOPE || n > (ssize_t)sizeof(input) || exact_read(0, input, n)) return 1;
            maintain_uploads(false);
        } else {
            if (channel < 0)
                channel = open(BMC_FILES_DEVICE, O_RDWR | O_CLOEXEC);
            n = channel < 0 ? -1 : read(channel, input, sizeof(input));
            if (n < 0) {
                int error = errno;
                if (!(failures++ % 100)) perror("epnfiles poll");
                close_channel(&channel);
                active_polls = 0;
                wait_after_error(error);
                continue;
            }
            failures = 0;
            if (!n) {
                /* Wi-Fi can leave milliseconds between blocks in the same transfer. */
                struct timespec delay = {.tv_nsec = 20000000};
                if (active_polls > network_polls) delay.tv_nsec = 80000;
                else if (active_polls) delay.tv_nsec = 1000000;
                if (active_polls) --active_polls;
                nanosleep(&delay, NULL);
                continue;
            }
        }
        if (n < ENVELOPE) continue;
        /* A lost SPI ACK must resend the result without repeating a rename or delete. */
        if (cached_length < ENVELOPE || memcmp(input, cached_input, ENVELOPE)) {
            memcpy(output, input, ENVELOPE);
            output_length = ENVELOPE + execute(input + ENVELOPE, n - ENVELOPE, output + ENVELOPE);
            memcpy(cached_input, input, n);
            cached_length = n;
        } else if ((size_t)n != cached_length || memcmp(input, cached_input, n)) {
            fprintf(stderr, "epnfiles: 同一事务收到不同内容\n");
            return 1;
        }
        if (stdio_mode) {
            put32(prefix, output_length);
            if (exact_write(1, prefix, 4) || exact_write(1, output, output_length)) return 1;
        } else {
            ssize_t written = write(channel, output, output_length);
            if (written < 0 && errno == EMSGSIZE && output_length > 1948 + ENVELOPE) {
                put32(output + ENVELOPE + 12, EMSGSIZE);
                put64(output + ENVELOPE + 16, get64(input + ENVELOPE + 16));
                put32(output + ENVELOPE + 24, 0);
                output_length = ENVELOPE + HEADER;
                written = write(channel, output, output_length);
            }
            if (written != (ssize_t)output_length) {
                if (written >= 0) errno = EIO;
                int error = errno;
                perror("epnfiles reply");
                close_channel(&channel);
                wait_after_error(error);
            } else if (get32(output + ENVELOPE + 12) == 0 &&
                       output[ENVELOPE + 6] == FS_POWER && output[ENVELOPE + 7] == 0) {
                /* The SPI controller needs a poll to deliver the completed EFS reply to BLE. */
                sleep(1);
                kill(1, SIGUSR2);
            }
            active_polls = fast_polls + network_polls;
        }
    }
    close_channel(&channel);
    maintain_uploads(true);
    if (singleton >= 0) close(singleton);
    return 0;
}
