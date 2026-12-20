/* The CLI uses a temporary regular file for sysfs. The UI already has a
 * test_pass_pop hook. Both read one response per line from the same fixture. */
#define BMC_SYSFS "./"
#define EPASS_BLE_LOCK "./ble.lock"
#define EPASS_PASS_DIR "store"
#define main epnbmc_main
#include "epnbmc.c"
#undef main
#include <assert.h>
#ifdef TEST_UI
#include "system/streetpass.h"
#endif

static const char *fault;

bool test_pass_pop(unsigned ack, char *reply, size_t cap)
{
    printf("pop %u\n", ack);
    return fgets(reply, cap, stdin) != NULL;
}

FILE *__real_fopen(const char *, const char *);
FILE *__wrap_fopen(const char *path, const char *mode)
{
    if (!strcmp(path, BMC_SYSFS "ble_request")) {
        unsigned ack;
        FILE *cmd = __real_fopen(path, "r");
        assert(cmd && fscanf(cmd, "ble-pass-pop %u", &ack) == 1);
        assert(!fclose(cmd) && !truncate(path, 0));
        static char line[2048];
        if (!test_pass_pop(ack, line, sizeof(line))) return NULL;
        return fmemopen(line, strlen(line), "r");
    }
    return __real_fopen(path, mode);
}

int __real_mkdir(const char *, mode_t);
int __wrap_mkdir(const char *path, mode_t mode)
{
    if (!strcmp(path, "/root/.epass")) return 0;
    assert(!strcmp(path, EPASS_PASS_DIR));
    return __real_mkdir(path, mode);
}

time_t __wrap_time(time_t *out)
{
    time_t now = strtol(getenv("NOW"), NULL, 10);
    if (out) *out = now;
    return now;
}

int __real_inflateInit2_(z_streamp, int, const char *, int);
int __wrap_inflateInit2_(z_streamp s, int bits, const char *version, int size)
{
    static int n;
    if (++n == 2 && !strcmp(fault, "init")) return Z_MEM_ERROR;
    return __real_inflateInit2_(s, bits, version, size);
}

int __real_inflate(z_streamp, int);
int __wrap_inflate(z_streamp s, int flush)
{
    static int n;
    if (++n == 2 && !strcmp(fault, "inflate")) return Z_MEM_ERROR;
    return __real_inflate(s, flush);
}

int __real_fsync(int);
int __wrap_fsync(int fd)
{
    struct stat st;
    assert(!fstat(fd, &st));
    if (!strcmp(fault, S_ISDIR(st.st_mode) ? "dir" : "file")) {
        errno = ENOSPC;
        return -1;
    }
    return __real_fsync(fd);
}

int main(int argc, char **argv)
{
    assert(argc == 3);
    fault = argv[2];
#ifdef TEST_UI
    if (!strcmp(argv[1], "ui")) return streetpass_sync_inbox() < 0;
#endif
    assert(!strcmp(argv[1], "cli"));
    return pass_sync();
}
