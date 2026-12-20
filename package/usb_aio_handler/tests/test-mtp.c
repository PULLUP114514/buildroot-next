// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdlib.h>
#include "mtp_operations/mtp_op_sendobject.c"
#include <assert.h>
#include <string.h>
#include <sys/resource.h>
#include <signal.h>

static fs_entry object;
static mtp_ctx ctx;
static fs_handles_db db;
static int file_fd, fail_close, usb_error, interrupts, chunks;
static char path[] = "/tmp/epass-mtp-XXXXXX";
static const char data[] = "ABCDEFGHIJKL";

int check_handle_access(mtp_ctx *context, fs_entry *entry, uint32_t handle, int writing, uint32_t *code)
{
    assert(writing);
    return 0;
}

fs_entry *get_entry_by_handle(fs_handles_db *handles, uint32_t handle)
{
    assert(handle == 1);
    return &object;
}

int entry_open(fs_handles_db *handles, fs_entry *entry, int flags, mode_t mode)
{
    assert(!(flags & (O_TRUNC | O_CREAT)));
    file_fd = open(path, flags, mode);
    assert(file_fd >= 0);
    return file_fd;
}

int entry_close(fs_handles_db *handles, fs_entry *entry)
{
    assert(close(file_fd) == 0);
    return fail_close ? -1 : 0;
}

ssize_t __real_write(int fd, const void *buffer, size_t count);
ssize_t __wrap_write(int fd, const void *buffer, size_t count)
{
    if (interrupts && fd == file_fd) {
        --interrupts;
        errno = EINTR;
        return -1;
    }
    return __real_write(fd, buffer, count > 3 ? 3 : count);
}

int read_usb(usb_gadget *device, unsigned char *buffer, int capacity)
{
    assert(capacity >= 8 && chunks++ == 0);
    if (usb_error) { errno = EIO; return -1; }
    memcpy(buffer, data + 4, 8);
    return 8;
}

uint32_t peek(void *buf, int pos, int n) { abort(); }
uint64_t peek64(void *buf, int pos, int n) { abort(); }
void timestamp(char *buf, int size) { if (size) buf[0] = 0; }

static void transfer(int split, int expected, int limit, int success)
{
    int fd = open(path, O_WRONLY | O_TRUNC);
    struct stat st;
    assert(fd >= 0 && !fstat(fd, &st) && !close(fd));
    ctx.send_device = st.st_dev;
    ctx.send_inode = st.st_ino;
    ctx.SendObjInfoHandle = 1;
    ctx.SendObjInfoSize = expected;
    ctx.usb_rd_buffer_max_size = split ? 16 : 8192;
    struct { MTP_PACKET_HEADER h; unsigned char data[12]; } packet = {
        .h = {24, MTP_CONTAINER_TYPE_DATA, MTP_OPERATION_SEND_OBJECT, 7}, .data = "ABCDEFGHIJKL"
    };
    int n = split ? 16 : 24, nr = 0;
    uint32_t params[5] = {0};
    struct rlimit old, cap;
    assert(!getrlimit(RLIMIT_FSIZE, &old));
    cap = old;
    cap.rlim_cur = limit;
    assert(!setrlimit(RLIMIT_FSIZE, &cap));
    interrupts = 2;
    chunks = 0;
    uint32_t code = mtp_op_SendObject(&ctx, &packet.h, &n, params, &nr);
    assert(!setrlimit(RLIMIT_FSIZE, &old));
    assert(code == (success ? MTP_RESPONSE_OK : MTP_RESPONSE_INCOMPLETE_TRANSFER));
    assert(!stat(path, &st) && st.st_size == object.size);
    assert(ctx.SendObjInfoSize == expected - object.size);
    assert(!ctx.transferring_file_data);
    if (success) {
        char output[12];
        fd = open(path, O_RDONLY);
        assert(fd >= 0 && read(fd, output, 12) == 12 && !memcmp(output, data, 12) && !close(fd));
    }
    printf("MTP split=%d limit=%d expected=%d actual=%ld response=%04x\n",
           split, limit, expected, (long)object.size, code);
}

int main(void)
{
    unsigned char buffer[16];
    ctx.rdbuffer2 = buffer;
    ctx.fs_db = &db;
    assert(!pthread_mutex_init(&ctx.inotify_mutex, NULL));
    signal(SIGXFSZ, SIG_IGN);
    int fd = mkstemp(path);
    assert(fd >= 0 && !close(fd));
    for (int split = 0; split < 2; ++split) {
        transfer(split, 12, 16, 1);
        transfer(split, 12, 4, 0);
        transfer(split, 12, 0, 0);
        transfer(split, 11, 16, 0);
        transfer(split, 13, 16, 0);
    }
    fail_close = 1;
    transfer(0, 12, 16, 0);
    fail_close = 0;
    usb_error = 1;
    transfer(1, 12, 16, 0);
    assert(!unlink(path));
}
