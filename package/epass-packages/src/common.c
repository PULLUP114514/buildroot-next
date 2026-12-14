#define _GNU_SOURCE
#include "packages.h"
#include <ctype.h>
#include <dirent.h>
#include <sys/wait.h>
#include <sys/file.h>
#ifndef STATX_MNT_ID_UNIQUE
#define STATX_MNT_ID_UNIQUE 0x4000U
#endif

int mkdirs(const char *dir)
{
    char path[PATHBUF];
    if (strlen(dir) >= sizeof(path)) return ENAMETOOLONG;
    strcpy(path, dir);
    for (char *p = path + 1; ; ++p) {
        if (*p && *p != '/') continue;
        char end = *p;
        *p = 0;
        struct stat st;
        if (mkdir(path, 0755) && errno != EEXIST) return errno;
        if (lstat(path, &st) || !S_ISDIR(st.st_mode)) return ENOTDIR;
        if (!end) return 0;
        *p = '/';
    }
}

int atomic_json(const char *file, json_t *value, bool persistent)
{
    char tmp[PATHBUF];
    if (snprintf(tmp, sizeof(tmp), "%s.XXXXXX", file) >= (int)sizeof(tmp)) return ENAMETOOLONG;
    int fd = mkstemp(tmp);
    if (fd < 0) return errno;
    int err = json_dumpfd(value, fd, JSON_COMPACT) ? EIO : 0;
    if (!err && persistent && fsync(fd)) err = errno;
    if (close(fd) && !err) err = errno;
    if (!err && rename(tmp, file)) err = errno;
    if (err) unlink(tmp);
    if (!err && persistent) sync();
    return err;
}

json_t *read_json(const char *path)
{
    struct stat st;
    if (lstat(path, &st) || !S_ISREG(st.st_mode) || st.st_size > 1024*1024) return NULL;
    return json_load_file(path, JSON_REJECT_DUPLICATES, NULL);
}

int execute(char **out, const char *const argv[])
{
    int fd[2], status;
    if (out) *out = NULL;
    if (pipe2(fd, O_CLOEXEC)) return errno;
    pid_t pid = fork();
    if (!pid) {
        dup2(fd[1], STDOUT_FILENO);
        execv(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(fd[1]);
    if (pid < 0) { close(fd[0]); return EAGAIN; }
    FILE *f = fdopen(fd[0], "r");
    if (!f) { close(fd[0]); waitpid(pid, NULL, 0); return EIO; }
    char buf[4096], *data = NULL;
    size_t len = 0, n;
    int err = 0;
    while ((n = fread(buf, 1, sizeof(buf), f))) {
        if (!out || err) continue;
        if (n + len > 1024*1024) { err = EFBIG; continue; }
        char *p = realloc(data, len+n+1);
        if (!p) { err = ENOMEM; continue; }
        data = p;
        memcpy(data+len, buf, n);
        data[len += n] = 0;
    }
    if (ferror(f)) err = EIO;
    fclose(f);
    while (waitpid(pid, &status, 0) < 0) if (errno != EINTR) { free(data); return ECHILD; }
    if (!WIFEXITED(status) || WEXITSTATUS(status)) err = EIO;
    if (!err && out) *out = data;
    else free(data);
    return err;
}

bool valid_id(const char *id)
{
    if (!id || *id < 'a' || *id > 'z' || strlen(id) > 40) return false;
    return !id[strspn(id, "abcdefghijklmnopqrstuvwxyz0123456789_-")];
}

static json_int_t unique_mount(void)
{
    struct statx sx;
    if (statx(AT_FDCWD, "/sd", AT_SYMLINK_NOFOLLOW,
                STATX_MNT_ID_UNIQUE, &sx) || !(sx.stx_mask & STATX_MNT_ID_UNIQUE)) return 0;
    return (json_int_t)sx.stx_mnt_id;
}

json_int_t mount_id(void)
{
    /* mountinfo's small numeric ID can be recycled immediately on card swap. */
    json_int_t unique = unique_mount();
    if (!unique) return 0;
    FILE *f = fopen("/proc/self/mountinfo", "r");
    if (!f) return 0;
    char line[2048], path[256];
    int id, result = 0;
    while (fgets(line, sizeof(line), f))
        if (sscanf(line, "%d %*s %*s %*s %255s", &id, path) == 2 &&
            !strcmp(path, "/sd") && strstr(line, " - vfat /dev/mmcblk")) result = id;
    fclose(f);
    return result && unique_mount() == unique ? unique : 0;
}

bool in_use(const char *path)
{
    DIR *proc = opendir("/proc");
    if (!proc) return true;
    struct dirent *d;
    bool active = false;
    while ((d = readdir(proc))) {
        if (!isdigit((unsigned char)d->d_name[0])) continue;
        for (int i = 0; i < 2; ++i) {
            char name[320], actual[PATHBUF];
            snprintf(name, sizeof(name), "/proc/%s/%s", d->d_name, i ? "cwd" : "exe");
            ssize_t n = readlink(name, actual, sizeof(actual)-1);
            if (n < 0) continue;
            actual[n] = 0;
            if (!strncmp(actual, path, strlen(path)) && (!actual[strlen(path)] || actual[strlen(path)] == '/'))
                active = true;
        }
        if (active) break;
    }
    closedir(proc);
    return active;
}

static int walk(const char *base, const char *rel, json_t *seen)
{
    char path[PATHBUF];
    if (snprintf(path, sizeof(path), "%s/%s", base, rel) >= (int)sizeof(path)) return -1;
    DIR *dir = opendir(path);
    if (!dir) return -1;
    int count = 0;
    struct dirent *d;
    while ((d = readdir(dir))) {
        const char *name = d->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        char key[256], lower[256];
        struct stat st;
        if (snprintf(key, sizeof(key), "%s%s", rel, name) >= 193 ||
            strpbrk(name, "\\:*?\"<>|") || name[strlen(name)-1] == '.' || name[strlen(name)-1] == ' ' ||
            fstatat(dirfd(dir), name, &st, AT_SYMLINK_NOFOLLOW)) { count = -1; break; }
        for (int i=0; (lower[i] = tolower((unsigned char)key[i])); i++) {}
        if (json_object_get(seen, lower)) { count = -1; break; }
        json_object_set_new(seen, lower, json_true());
        if (S_ISDIR(st.st_mode)) {
            strcat(key, "/");
            int n = walk(base, key, seen);
            if (n < 0) { count = -1; break; }
            count += n;
        } else {
            if (!S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_size > UINT32_MAX) { count = -1; break; }
            count++;
        }
    }
    closedir(dir);
    return count;
}

bool valid_tree(const char *base)
{
    json_auto_t *seen = json_object();
    struct stat st;
    return !lstat(base, &st) && S_ISDIR(st.st_mode) && walk(base, "", seen) > 0;
}

json_t *lookup(json_t *items, const char *id, const char *source)
{
    size_t i;
    json_t *r;
    EACH(items, i, r) {
        if (!strcmp(str(r,"id"),id) && (!source || !strcmp(str(r,"source"),source))) return r;
    }
    return NULL;
}
