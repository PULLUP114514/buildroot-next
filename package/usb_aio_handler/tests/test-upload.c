// SPDX-License-Identifier: GPL-2.0-or-later
#include "file_ops.h"
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static usb_responder_file_ops_t ops;
static char path[512];
static int inject, calls;

int __real_fchmod(int, mode_t);
int __wrap_fchmod(int fd, mode_t mode)
{
    ++calls;
    if (inject) {
        errno = EPERM;
        return -1;
    }
    return __real_fchmod(fd, mode);
}

static void write_file(const char *name, const char *value)
{
    FILE *f = fopen(name, "wx");
    assert(f && fputs(value, f) >= 0 && !fclose(f));
}

static void verify(const char *name, const char *value)
{
    char buf[64] = {0};
    FILE *f = fopen(name, "rb");
    assert(f && fread(buf, 1, sizeof(buf), f) == strlen(value));
    assert(!strcmp(buf, value) && !fclose(f));
}

static void begin(unsigned id, const char *perm)
{
    assert(usb_responder_file_begin_upload(&ops, id, path, "nand", perm));
}

static void chunk(unsigned id, const char *value)
{
    assert(usb_responder_file_append_upload_chunk(&ops, id, (const uint8_t *)value, strlen(value)));
}

int main(void)
{
    char dir[] = "/tmp/epass-upload-XXXXXX";
    struct stat st;
    assert(mkdtemp(dir) && usb_responder_file_ops_init(&ops));
    snprintf(path, sizeof(path), "%s/target", dir);
    write_file(path, "OLD");
    for (inject = 1; inject >= 0; --inject) {
        calls = 0;
        begin(1, "0650");
        chunk(1, "NEW");
        assert(usb_responder_file_finish_upload(&ops, 1) == !inject);
        assert(calls == 1);
        verify(path, inject ? "OLD" : "NEW");
    }
    assert(!stat(path, &st) && (st.st_mode & 0777) == 0650);
    usb_responder_file_ops_shutdown(&ops);
    assert(!unlink(path) && !rmdir(dir));
    puts("USB permission failure preserves original and success applies requested mode");
}
