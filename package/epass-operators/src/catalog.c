#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "thumbnail.h"
#include "operators.h"
#include "sha256.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <jansson.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef NAND_ASSETS
#define NAND_ASSETS "/assets"
#endif
#ifndef SD_ASSETS
#define SD_ASSETS "/sd/assets"
#endif
#ifndef OPERATOR_CACHE
#define OPERATOR_CACHE "/run/epass-operators"
#endif
#ifndef DISPIMG_DIR
#define DISPIMG_DIR "/dispimg"
#endif
#ifndef MOUNTINFO
#define MOUNTINFO "/proc/self/mountinfo"
#endif
#define CONFIG_LIMIT (128 * 1024)
#define ICON_LIMIT (4 * 1024 * 1024)
#define DISPIMG_LIMIT (16 * 1024 * 1024)
#define DISPIMG_THUMB_SIDE 240
#define CATALOG_LIMIT (2 * 1024 * 1024)
#define CACHE_LIMIT (8 * 1024 * 1024)

bool sd_mounted(void)
{
    FILE *file = fopen(MOUNTINFO, "r");
    if (!file) return false;
    char line[2048], mount[256], source[256];
    bool found = false;
    while (fgets(line, sizeof(line), file)) {
        char *sep = strstr(line, " - ");
        if (sep && sscanf(line, "%*s %*s %*s %*s %255s", mount) == 1 && !strcmp(mount, "/sd") &&
            sscanf(sep + 3, "%*s %255s", source) == 1 && !strncmp(source, "/dev/mmcblk", 11)) { found = true; break; }
    }
    fclose(file);
    return found;
}

bool component(const char *s)
{
    if (!*s || !strcmp(s, ".") || !strcmp(s, "..") || strlen(s) > NAME_MAX) return false;
    for (; *s; ++s) if ((unsigned char)*s < 32 || *s == '/' || *s == '\\' || *s == 127) return false;
    return true;
}

int open_source(int dir, const char *path)
{
    if (!path || strlen(path) >= PATH_MAX) { errno = EINVAL; return -1; }
    char buf[PATH_MAX], *part = buf, *end;
    strcpy(buf, path);
    int current = dup(dir);
    if (current < 0) return -1;
    do {
        end = strchr(part, '/');
        if (end) *end = 0;
        if (!component(part)) { close(current); errno = EINVAL; return -1; }
        int next = openat(current, part, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | (end ? O_DIRECTORY : 0));
        int err = errno;
        close(current);
        if (next < 0) { errno = err; return -1; }
        current = next;
        if (end) part = end + 1;
    } while (end);
    return current;
}

static int bounded_read(int fd, size_t limit, unsigned char **bytes, size_t *length)
{
    struct stat st;
    if (fstat(fd, &st)) return errno;
    if (!S_ISREG(st.st_mode)) return EINVAL;
    if (st.st_size <= 0 || (uintmax_t)st.st_size > limit) return EFBIG;
    *length = (size_t)st.st_size;
    unsigned char *buf = malloc(*length);
    if (!buf) return ENOMEM;
    size_t pos = 0;
    while (pos < *length) {
        ssize_t n = read(fd, buf + pos, *length - pos);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { int err = n < 0 ? errno : EIO; free(buf); return err; }
        pos += n;
    }
    *bytes = buf;
    return 0;
}

static const char *string_field(json_t *obj, const char *name, const char *def)
{
    const char *s = json_string_value(json_object_get(obj, name));
    return s ? s : def;
}

json_t *config(int dir)
{
    unsigned char *data = NULL;
    size_t n;
    int fd = open_source(dir, "epconfig.json");
    if (fd < 0) return NULL;
    int err = bounded_read(fd, CONFIG_LIMIT, &data, &n);
    close(fd);
    if (err) { errno = err; return NULL; }
    json_t *obj = json_loadb((char *)data, n, JSON_REJECT_DUPLICATES, NULL);
    free(data);
    json_t *version = json_object_get(obj, "version");
    if (!json_is_integer(version) || json_integer_value(version) < 0 || json_integer_value(version) > 3 ||
        !component(string_field(obj, "uuid", ""))) {
        json_decref(obj); errno = EBADMSG; return NULL;
    }
    return obj;
}

static void hex_digest(const uint8_t digest[32], char hex[65])
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < 32; ++i) {
        hex[2*i] = digits[digest[i] >> 4]; hex[2*i+1] = digits[digest[i] & 15];
    }
    hex[64] = 0;
}

static bool image_header(const unsigned char *p, size_t n)
{
    return (n >= 8 && !memcmp(p, "\x89PNG\r\n\x1a\n", 8)) || (n >= 2 && p[0] == 255 && p[1] == 216);
}

int hash_stream(int fd, char hex[65], size_t limit)
{
    uint8_t data[8192], sum[32];
    size_t size = 0;
    sha256_ctx hash;
    sha256_init(&hash);
    for (;;) {
        ssize_t n = read(fd, data, sizeof(data));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return errno;
        if (!n) break;
        if ((size_t)n > limit - size) return EFBIG;
        size += n;
        sha256_update(&hash, data, n);
    }
    sha256_final(&hash, sum); hex_digest(sum, hex);
    return 0;
}

static int icon_digest(int dir, const char *icon, char hex[65])
{
    int fd = open_source(dir, icon);
    if (fd < 0) return errno;
    struct stat st;
    int err = 0;
    if (fstat(fd, &st)) err = errno;
    else if (!S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > ICON_LIMIT) err = EFBIG;
    else {
        /* FAT and some NAND filesystems allow same-size replacements in one timestamp tick. */
        uint8_t header[8];
        ssize_t count = pread(fd, header, sizeof(header), 0);
        err = count < 0 ? errno : !image_header(header, (size_t)count) ? ENOTSUP : hash_stream(fd, hex, ICON_LIMIT);
    }
    close(fd);
    return err;
}

const char *asset_root(bool sd) { return sd ? SD_ASSETS : NAND_ASSETS; }

static bool tree_bytes(int dir, unsigned depth, json_int_t *bytes)
{
    if (depth > 32) return false;
    int fd = openat(dir, ".", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    DIR *stream = fdopendir(fd);
    if (!stream) { close(fd); return false; }
    bool ok = true;
    while (ok) {
        errno = 0;
        struct dirent *entry = readdir(stream);
        if (!entry) { ok = !errno; break; }
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        struct stat st;
        if (fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW)) { ok = false; break; }
        if (S_ISREG(st.st_mode)) {
            if (st.st_size > INT64_MAX - *bytes) { ok = false; break; }
            *bytes += st.st_size;
        } else if (S_ISDIR(st.st_mode)) {
            int child = openat(fd, name, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
            if (child < 0) { ok = false; break; }
            ok = tree_bytes(child, depth + 1, bytes);
            close(child);
        }
    }
    closedir(stream);
    return ok;
}

json_t *entry_record(int dir, const char *name, bool sd)
{
    json_t *obj = config(dir);
    if (!obj) return NULL;
    const char *icon = string_field(obj, "icon", "");
    char hex[65], path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", sd ? "/sd/assets" : "/assets", name);
    bool available = *icon && !icon_digest(dir, icon, hex);
    json_t *record = json_pack("{s:s,s:s,s:s,s:O,s:s,s:s,s:s,s:s,s:o,s:o,s:O}",
        "storage", sd ? "sd" : "nand", "dirName", name, "path", path,
        "version", json_object_get(obj, "version"), "uuid", string_field(obj, "uuid", ""),
        "name", string_field(obj, "name", name), "description", string_field(obj, "description", ""),
        "screen", string_field(obj, "screen", ""), "icon", available ? json_string(icon) : json_null(),
        "iconVersion", available ? json_string(hex) : json_null(), "config", obj);
    json_int_t bytes = 0;
    if (record && tree_bytes(dir, 0, &bytes))
        json_object_set_new(record, "bytes", json_integer(bytes));
    json_decref(obj);
    if (!record) errno = ENOMEM;
    return record;
}

int write_json(const char *path, json_t *value)
{
    char temp[PATH_MAX];
    if (snprintf(temp, sizeof(temp), "%s.XXXXXX", path) >= (int)sizeof(temp)) return ENAMETOOLONG;
    int fd = mkstemp(temp);
    if (fd < 0) return errno;
    int err = json_dumpfd(value, fd, JSON_COMPACT) ? EIO : 0;
    if (!err && fsync(fd)) err = errno;
    if (close(fd) && !err) err = errno;
    if (!err && rename(temp, path)) err = errno;
    if (err) unlink(temp);
    return err;
}

json_t *read_index(void)
{
    json_t *catalog = json_load_file("catalog.json", JSON_REJECT_DUPLICATES, NULL);
    if (!json_is_array(json_object_get(catalog, "items"))) {
        json_decref(catalog);
        errno = EBADMSG;
        return NULL;
    }
    return catalog;
}

static int compare_record(const void *a, const void *b)
{
    json_t *x=*(json_t *const *)a, *y=*(json_t *const *)b;
    int media=strcmp(string_field(x,"storage",""),string_field(y,"storage",""));
    return media ? media : strcmp(string_field(x,"dirName",""),string_field(y,"dirName",""));
}

int publish_index(json_t *catalog)
{
    json_t *items=json_object_get(catalog,"items"), *sorted=json_array();
    size_t n=json_array_size(items);
    json_t **p=calloc(n?n:1,sizeof(*p));
    if (!p || !sorted) { free(p); json_decref(sorted); return ENOMEM; }
    for (size_t i=0;i<n;i++) p[i]=json_array_get(items,i);
    qsort(p,n,sizeof(*p),compare_record);
    int err=0;
    for (size_t i=0;i<n && !err;i++) if (json_array_append(sorted,p[i])) err=ENOMEM;
    free(p);
    if (!err && json_object_set(catalog,"items",sorted)) err=ENOMEM;
    json_decref(sorted);
    return err ? err : write_json("catalog.json",catalog);
}

static int by_name(const struct dirent **a, const struct dirent **b) { return strcmp((*a)->d_name, (*b)->d_name); }
static int visible(const struct dirent *e) { return e->d_name[0] != '.' && component(e->d_name); }

static int scan(json_t *list, bool sd)
{
    if (sd && !sd_mounted()) return 0;
    const char *base = sd ? SD_ASSETS : NAND_ASSETS;
    int root = open(base, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (root < 0) return errno == ENOENT ? 0 : errno;
    struct dirent **entries;
    int n = scandir(base, &entries, visible, by_name);
    if (n < 0) { int err = errno; close(root); return err; }
    int err = 0;
    for (int i = 0; i < n; ++i) {
        if (!err) {
            int dir = openat(root, entries[i]->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
            if (dir >= 0) {
                json_t *record = entry_record(dir, entries[i]->d_name, sd);
                if (record) { if (json_array_append_new(list, record)) err = ENOMEM; }
                else if (errno == ENOMEM) err = ENOMEM;
                close(dir);
            }
            else if (errno != ENOENT && errno != ENOTDIR && errno != ELOOP) err = errno;
        }
        free(entries[i]);
    }
    free(entries); close(root);
    return err;
}

int rescan_index(const char *store)
{
    bool nand = !strcmp(store, "all") || !strcmp(store, "nand");
    bool sd = !strcmp(store, "all") || !strcmp(store, "sd");
    if (!nand && !sd) return EINVAL;
    json_t *catalog = (nand && sd) || (access("catalog.json", F_OK) && errno == ENOENT) ?
                      json_pack("{s:[]}", "items") : read_index();
    if (!catalog) return errno;
    json_t *items = json_object_get(catalog, "items");
    for (size_t i = json_array_size(items); i--;) {
        const char *s = string_field(json_array_get(items, i), "storage", "");
        if ((!strcmp(s, "nand") && nand) || (!strcmp(s, "sd") && sd)) json_array_remove(items, i);
    }
    int err = nand ? scan(items, false) : 0;
    if (!err && sd) err = scan(items, true);
    if (!err) err = publish_index(catalog);
    json_decref(catalog);
    return err;
}

static int compact_catalog(FILE *out, char hex[65])
{
    json_t *catalog = read_index();
    if (!catalog) return errno;
    size_t i;
    json_t *row;
    json_array_foreach(json_object_get(catalog, "items"), i, row) json_object_del(row, "config");
    int err = json_dumpf(catalog, out, JSON_COMPACT) || fflush(out) || fseeko(out, 0, SEEK_SET) ? EIO : 0;
    json_decref(catalog);
    if (!err) err = hash_stream(fileno(out), hex, CATALOG_LIMIT);
    return err;
}

static int make_dispimg_thumbnail(const char *name, FILE *out, char hex[65])
{
    if (!component(name) || name[0] == '.') return EINVAL;
    int root = open(DISPIMG_DIR, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    if (root < 0) return errno;
    int fd = openat(root, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    int err = fd < 0 ? errno : 0;
    close(root);
    if (err) return err;
    struct stat st;
    if (fstat(fd, &st)) err = errno;
    else if (!S_ISREG(st.st_mode)) err = EINVAL;
    else if (st.st_size <= 0 || (uintmax_t)st.st_size > DISPIMG_LIMIT) err = EFBIG;
    else err = hash_stream(fd, hex, DISPIMG_LIMIT);
    if (err) { close(fd); return err; }
    char namebuf[96];
    snprintf(namebuf, sizeof(namebuf), "dispimg-v1-%s.jpg", hex);
    if (access(namebuf, F_OK) == 0) { close(fd); return 0; }
    if (lseek(fd, 0, SEEK_SET) < 0) { err = errno; close(fd); return err; }
    FILE *in = fdopen(fd, "rb");
    if (!in) { err = errno; close(fd); return err; }
    err = image_thumbnail_stream(in, DISPIMG_THUMB_SIDE, out);
    fclose(in);
    return err;
}

static int make_thumbnail(const char *path, FILE *out, char hex[65])
{
    if (!strncmp(path, "/dispimg/", 9)) return make_dispimg_thumbnail(path + 9, out, hex);
    bool sd = !strncmp(path, "/sd/assets/", 11);
    if (!sd && strncmp(path, "/assets/", 8)) return EINVAL;
    const char *name = path + (sd ? 11 : 8);
    if (!component(name) || name[0] == '.') return EINVAL;
    if (sd && !sd_mounted()) return ENODEV;
    int root = open(sd ? SD_ASSETS : NAND_ASSETS, O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    if (root < 0) return errno;
    int dir = openat(root, name, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    int err = dir < 0 ? errno : 0;
    close(root);
    if (err) return err;
    json_t *catalog = read_index();
    if (!catalog) { close(dir); return errno; }
    size_t i;
    json_t *entry;
    const char *icon = NULL;
    json_array_foreach(json_object_get(catalog, "items"), i, entry) {
        if (!strcmp(string_field(entry, "path", ""), path)) {
            icon = json_string_value(json_object_get(entry, "icon"));
            break;
        }
    }
    int fd = icon ? open_source(dir, icon) : -1;
    err = fd < 0 ? (icon ? errno : ENOENT) : 0;
    json_decref(catalog); close(dir);
    if (err) return err;
    unsigned char *data = NULL;
    size_t length = 0;
    err = bounded_read(fd, ICON_LIMIT, &data, &length);
    close(fd);
    if (!err) {
        uint8_t sum[32];
        sha256(data, length, sum); hex_digest(sum, hex);
        char namebuf[96];
        snprintf(namebuf, sizeof(namebuf), "thumb-v1-%s.jpg", hex);
        if (access(namebuf, F_OK)) err = operator_thumbnail(data, length, out);
    }
    free(data);
    return err;
}

static int cache_usage(off_t *used)
{
    *used = 0;
    DIR *dir = opendir(".");
    if (!dir) return errno;
    time_t now = time(NULL);
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        bool artifact = !strncmp(entry->d_name, "catalog-", 8) || !strncmp(entry->d_name, "thumb-v1-", 9) ||
                        !strncmp(entry->d_name, "dispimg-v1-", 11) || !strncmp(entry->d_name,"pack-",5);
        if (!artifact) continue;
        struct stat st;
        if (!lstat(entry->d_name, &st)) {
            if (st.st_mtime < now - 300 && !unlink(entry->d_name)) continue;
            *used += st.st_size;
        }
    }
    closedir(dir);
    return 0;
}

static int run(const char *op, const char *path)
{
    bool catalog = !strcmp(op, "catalog");
    if ((catalog && strcmp(path, "/")) || (!catalog && strcmp(op, "thumbnail"))) return EINVAL;

    off_t used;
    int err = cache_usage(&used);
    if (err) return err;
    /* Only the lock holder writes these names. A killed helper may leave the previous temporary file. */
    unlink(".result.tmp");
    FILE *out = fopen(".result.tmp", "w+b");
    if (!out) return errno;
    char hex[65], name[96];
    err = catalog ? compact_catalog(out, hex) : make_thumbnail(path, out, hex);
    if (fclose(out) && !err) err = errno;
    if (!err) {
        const char *pattern = catalog ? "catalog-%s.json" :
            !strncmp(path, "/dispimg/", 9) ? "dispimg-v1-%s.jpg" : "thumb-v1-%s.jpg";
        snprintf(name, sizeof(name), pattern, hex);
        if (access(name, F_OK) == 0) {
            if (utimensat(AT_FDCWD, name, NULL, 0)) err = errno;
        } else {
            struct stat st;
            if (stat(".result.tmp", &st)) err = errno;
            else if (st.st_size > CACHE_LIMIT - used) err = ENOSPC;
            else if (rename(".result.tmp", name)) err = errno;
        }
    }
    unlink(".result.tmp");
    if (!err && printf("%s/%s", OPERATOR_CACHE, name) < 0) err = EIO;
    return err;
}

int take_lock(void)
{
    int fd = open("lock", O_CREAT | O_CLOEXEC | O_WRONLY | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    if (flock(fd, LOCK_EX)) { int e = errno; close(fd); errno = e; return -1; }
    return fd;
}

int main(int argc, char **argv)
{
    umask(0077);
    int err = 0;
    if ((mkdir(OPERATOR_CACHE, 0700) && errno != EEXIST) || chdir(OPERATOR_CACHE)) err = errno;
    else if (argc == 3 && !strcmp(argv[1], "manage")) err = package_command(argv[2]);
    else if (argc == 2 && !strcmp(argv[1], "watch")) err = package_watch();
    else {
        int lock = take_lock();
        if (lock < 0) err = errno;
        else {
            if (access("catalog.json", F_OK)) {
                err = recover_stages(false);
                if (!err && sd_mounted()) err = recover_stages(true);
                if (!err) err = rescan_index("all");
            }
            if (!err && argc == 3 && !strcmp(argv[1], "rescan")) err = package_rescan(argv[2],false);
            else if (!err && argc == 2 && !strcmp(argv[1],"sdchange")) err=package_rescan("sd",true);
            else if (!err && argc == 3) err = run(argv[1], argv[2]);
            else if (!err && !(argc == 2 && !strcmp(argv[1], "init"))) err = EINVAL;
            close(lock);
        }
    }
    if (err) fprintf(stderr, "epass-operators: %s\n", strerror(err));
    return err > 0 && err < 126 ? err : (err ? EIO : 0);
}
