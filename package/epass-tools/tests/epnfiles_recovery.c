/* Run inside a fresh temporary working directory, on the host or D1s. */
#define EPASS_TEST_VOLUME "."
#define main epnfiles_entry
#include "epnfiles.c"
#undef main
#include <assert.h>

static unsigned fail_removals;
int __real_unlinkat(int dir, const char *name, int flags);
int __wrap_unlinkat(int dir, const char *name, int flags)
{
    if (fail_removals && !strncmp(name, "part-", 5)) {
        --fail_removals;
        errno = EIO;
        return -1;
    }
    return __real_unlinkat(dir, name, flags);
}

static size_t request(uint8_t *packet, uint32_t seq, unsigned op, const char *name,
                      uint64_t offset, uint32_t count)
{
    memset(packet, 0, HEADER);
    put32(packet, MAGIC);
    packet[4] = 1;
    packet[6] = op;
    put32(packet + 8, seq);
    put64(packet + 16, offset);
    put32(packet + 24, count);
    put32(packet + 28, strlen(name));
    memcpy(packet + HEADER, name, strlen(name));
    return HEADER + strlen(name);
}

static void replay(void)
{
    int in[2], out[2], status;
    assert(pipe(in) == 0 && pipe(out) == 0);
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) {
        close(in[1]); close(out[0]);
        assert(dup2(in[0], 0) == 0 && dup2(out[1], 1) == 1);
        close(in[0]); close(out[1]);
        char *argv[] = {"epnfiles", "--stdio", NULL};
        _exit(epnfiles_entry(2, argv));
    }
    close(in[0]); close(out[1]);
    const char *names[] = {"first", "first", "other", "longer", "first", "second"};
    for (unsigned n = 0; n < 6; n++) {
        uint8_t buf[128] = {0};
        bool clash = n == 2 || n == 3;
        uint32_t seq = clash ? 50 + n : 7;
        size_t size = ENVELOPE + request(buf + 4 + ENVELOPE, seq, FS_MKDIR, names[n], 0, 0);
        put32(buf, size);
        put64(buf + 4, n == 5 ? 18 : 17);
        assert(!exact_write(in[1], buf, size + 4));
        assert(!exact_read(out[0], buf, 4) && get32(buf) == ENVELOPE + HEADER);
        assert(!exact_read(out[0], buf, ENVELOPE + HEADER));
        assert(get64(buf) == (n == 5 ? 18 : 17));
        assert(get32(buf + ENVELOPE + 8) == seq);
        assert(get32(buf + ENVELOPE + 12) == (clash ? EPROTO : 0));
    }
    close(in[1]); close(out[0]);
    assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    assert(!rmdir("first") && !rmdir("second"));
    assert(access("other", F_OK) && access("longer", F_OK));
    puts("PASS original ACK retained, conflicting bodies refused, new request served");
}

static size_t page(const char *path, uint64_t *cursor, uint32_t limit, uint8_t *reply, int error)
{
    uint8_t packet[128];
    size_t n = request(packet, 1, FS_LIST, path, *cursor, limit);
    size_t length = execute(packet, n, reply);
    assert(get32(reply + 12) == (uint32_t)error);
    assert(length == HEADER + get32(reply + 24));
    if (error || length == HEADER) {
        assert(length == HEADER && get64(reply + 16) == *cursor);
    } else {
        assert(get64(reply + 16) >> 62 == 1);
        assert(*cursor < get64(reply + 16));
        if (*cursor) assert(*cursor >> 32 == get64(reply + 16) >> 32);
        *cursor = get64(reply + 16);
    }
    return length - HEADER;
}

static void pages(void)
{
    char path[64];
    uint8_t reply[1948];
    uint64_t cursor = 0;
    assert(!mkdir("listing", 0700) && !mkdir("different", 0700));
    assert(!page("listing", &cursor, 1916, reply, 0));
    for (int i = 0; i < 351; i++) {
        snprintf(path, sizeof(path), "listing/item%04d", i);
        assert(!mkdir(path, 0700));
    }
    page("listing", &cursor, 9, reply, EMSGSIZE);
    assert(page("listing", &cursor, 1916, reply, 0) == 1910 && (uint32_t)cursor == 191);
    uint64_t first = cursor;
    snprintf(path, sizeof(path), "listing/%.8s", reply + HEADER + 2);
    assert(page("listing", &cursor, 1916, reply, 0) == 1600 && (uint32_t)cursor == 351);
    assert(!page("listing", &cursor, 1916, reply, 0));
    page("different", &first, 1916, reply, ESTALE);
    assert(!rmdir(path));
    page("listing", &first, 1916, reply, ESTALE);
    assert(!mkdir("listing/new-name", 0700));
    page("listing", &first, 1916, reply, ESTALE);
    assert(!rmdir("listing/new-name"));
    cursor = 191;
    page("listing", &cursor, 1916, reply, ESTALE);
    cursor = 0;
    assert(page("listing", &cursor, 1916, reply, 0) == 1910);
    uint64_t beyond = cursor + 1000;
    page("listing", &beyond, 1916, reply, ESTALE);
    assert(page("listing", &cursor, 1916, reply, 0) == 1590 && (uint32_t)cursor == 350);
    assert(!page("listing", &cursor, 1916, reply, 0));
    puts("PASS 351 entries, changed/deleted/wrong directory rejected, refreshed 350");
}

static void cancellation(void)
{
    const char *name = "listing/.epass-upload-abcd";
    uint8_t packet[128], reply[128];
    staging_enabled = true;
    for (unsigned i = 0; i < 3; i++) {
        size_t length = request(packet, 1, FS_CREATE_EXCL, name, 0, 0);
        assert(execute(packet, length, reply) == HEADER && !get32(reply + 12));
        struct upload *u = lookup_upload(name);
        assert(u && !u->cancelling);
        assert(write(u->file, "contents", 8) == 8);
        char part[128];
        snprintf(part, sizeof(part), "%s/%s", UPLOAD_DIR, u->part);
        fail_removals = 1;
        length = request(packet, 2, FS_REMOVE, name, 0, 0);
        assert(execute(packet, length, reply) == HEADER && get32(reply + 12) == EIO);
        assert(lookup_upload(name) == u && u->cancelling && !access(part, F_OK));
        length = request(packet, 3, FS_TRUNCATE, name, 12, 0);
        assert(execute(packet, length, reply) == HEADER && get32(reply + 12) == ENOENT);
        if (i == 1) {
            assert(!unlink(part));
            int f = open(part, O_WRONLY | O_CREAT | O_EXCL, 0600);
            assert(f >= 0 && !close(f));
        }
        if (i == 2) {
            length = request(packet, 4, FS_REMOVE, name, 0, 0);
            assert(execute(packet, length, reply) == HEADER && !get32(reply + 12));
        } else {
            u->updated -= 2000;
            expire_uploads(false);
        }
        assert(!lookup_upload(name));
        if (i == 1) assert(!unlink(part));
        else assert(access(part, F_OK) && errno == ENOENT);
    }
    puts("PASS cancelled upload isolated, transient unlink retried, replacement preserved");
}

int main(void)
{
    replay();
    pages();
    cancellation();
    return 0;
}
