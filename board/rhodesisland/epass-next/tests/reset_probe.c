#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "factory_reset.h"

static const char *fault;

int __real_fsync(int);
int __real_close(int);
int __real_rename(const char *, const char *);

static int io_error(void)
{
    errno = EIO;
    return -1;
}

int __wrap_fsync(int fd)
{
    return !strcmp(fault, "fsync") ? io_error() : __real_fsync(fd);
}

int __wrap_close(int fd)
{
    int rc = __real_close(fd);
    return !strcmp(fault, "close") ? io_error() : rc;
}

int __wrap_rename(const char *from, const char *to)
{
    return !strcmp(fault, "rename") ? io_error() : __real_rename(from, to);
}

int main(int argc, char **argv)
{
    char error[128] = {0};
    assert(argc == 3);
    fault = argv[2];
    int rc = factory_reset_write_marker(argv[1], error, sizeof(error));
    printf("reset %s rc=%d %s\n", fault, rc, error);
    assert(rc == (strcmp(fault, "success") ? -1 : 0));
    return 0;
}
