// SPDX-License-Identifier: GPL-2.0-or-later
/* Exercise the real file request handlers and frame CRC in a private directory. */
#include "responder.c"
#include <assert.h>
#include <sys/stat.h>

#define CATALOG EPASS_PACKAGES_RUN "/catalog.json"
#define TARGET "live/catalog.json"
#define PIECE (1024u * 1024u)
static responder_runtime_t rt;

static usb_responder_frame_t request(uint16_t type, usb_responder_kv_t *args, size_t count)
{
    usb_responder_frame_t in = {0}, out;
    size_t length;
    int fd = open("response", O_CREAT | O_EXCL | O_RDWR, 0600);
    assert(fd >= 0 && unlink("response") == 0);
    rt.ep_in_fd = fd;
    in.header.request_id = 3;
    in.header.type = type;
    assert(usb_responder_protocol_encode_kv(args, count, &in.payload, &length));
    in.header.payload_len = length;
    assert(type == USB_RESPONDER_MSG_FILE_STAT ? handle_file_stat(&rt, &in) : handle_file_get(&rt, &in));
    usb_responder_protocol_frame_free(&in);
    assert(lseek(fd, 0, SEEK_SET) == 0);
    assert(usb_responder_protocol_read_frame(fd, USB_RESPONDER_MAX_PAYLOAD, &out));
    assert(out.header.request_id == 3 && close(fd) == 0);
    return out;
}

static size_t check_stat(char *path, const char *type)
{
    usb_responder_kv_t arg = {"path", path}, fields[4];
    usb_responder_frame_t reply = request(USB_RESPONDER_MSG_FILE_STAT, &arg, 1);
    assert(reply.header.type == USB_RESPONDER_MSG_STATUS);
    size_t count = 0;
    assert(usb_responder_protocol_decode_kv(reply.payload, reply.header.payload_len, fields, 4, &count));
    assert(count == 4 && !strcmp(kv_get(fields, count, "type"), type));
    size_t size = strtoul(kv_get(fields, count, "size"), NULL, 10);
    usb_responder_protocol_kv_free(fields, count);
    usb_responder_protocol_frame_free(&reply);
    return size;
}

static void download(size_t size)
{
    usb_responder_kv_t args[] = {{"path", CATALOG}, {"offset", NULL}, {"length", "1048576"}};
    usb_responder_frame_t whole = request(USB_RESPONDER_MSG_FILE_GET, args, 1);
    assert(whole.header.type == USB_RESPONDER_MSG_ERROR);
    usb_responder_protocol_frame_free(&whole);
    FILE *src = fopen(TARGET, "rb");
    assert(src);
    unsigned frames = 0;
    for (size_t pos = 0; pos < size; pos += PIECE) {
        char offset[32];
        snprintf(offset, sizeof(offset), "%zu", pos);
        args[1].value = offset;
        usb_responder_frame_t reply = request(USB_RESPONDER_MSG_FILE_GET, args, 3);
        assert(reply.header.type == USB_RESPONDER_MSG_FILE_GET);
        size_t needed = size - pos > PIECE ? PIECE : size - pos;
        assert(reply.header.payload_len == needed);
        for (size_t i = 0; i < needed;) {
            uint8_t buf[8192];
            size_t n = needed - i > sizeof(buf) ? sizeof(buf) : needed - i;
            assert(fread(buf, 1, n, src) == n && !memcmp(buf, reply.payload + i, n));
            i += n;
        }
        usb_responder_protocol_frame_free(&reply);
        ++frames;
    }
    assert(fgetc(src) == EOF && !ferror(src) && !fclose(src));
    printf("PASS %zu bytes, single frame rejected, %u ranged replies with CRC and full content verified\n",
           size, frames);
}

int main(void)
{
    char tmp[] = ".epass-usb-catalog-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp) && usb_responder_file_ops_init(&rt.files));
    assert(!mkdir("live", 0700));
    FILE *cat = fopen("catalog.json", "wx");
    assert(cat && fputs("{\"data\":\"", cat) >= 0);
    char data[8192];
    for (unsigned i = 0; i < USB_RESPONDER_MAX_PAYLOAD / sizeof(data); ++i) {
        memset(data, 'a' + (i % 26), sizeof(data));
        assert(fwrite(data, 1, sizeof(data), cat) == sizeof(data));
    }
    assert(fputs("\"}", cat) >= 0);
    long bytes = ftell(cat);
    assert(bytes > USB_RESPONDER_MAX_PAYLOAD && !fclose(cat));
    assert(check_stat(CATALOG, "file") == (size_t)bytes);
    assert(!rename("catalog.json", TARGET) && !symlink(TARGET, "catalog.json"));
    size_t size = check_stat(CATALOG, "file");
    assert(size == (size_t)bytes);
    download(size);
    assert(!symlink(TARGET, "other"));
    assert(check_stat(EPASS_PACKAGES_RUN "/other", "link") == strlen(TARGET));
    assert(!unlink("catalog.json") && !symlink("other", "catalog.json"));
    assert(check_stat(CATALOG, "link") == strlen("other"));
    assert(!unlink("catalog.json") && !symlink(TARGET, "catalog.json"));
    assert(!rename(TARGET, "data") && !symlink("../data", TARGET));
    assert(check_stat(CATALOG, "link") == strlen("../data"));
    assert(!unlink(TARGET) && !rmdir("live") && !symlink(".", "live"));
    usb_responder_kv_t arg = {"path", CATALOG};
    usb_responder_frame_t reply = request(USB_RESPONDER_MSG_FILE_STAT, &arg, 1);
    assert(reply.header.type == USB_RESPONDER_MSG_ERROR);
    usb_responder_protocol_frame_free(&reply);
    usb_responder_file_ops_shutdown(&rt.files);
    assert(!unlink("data") && !unlink("catalog.json") && !unlink("other") && !unlink("live"));
    assert(!chdir("..") && !rmdir(tmp));
    puts("PASS ordinary catalog, published alias, unrelated and nested links, symlinked live directory");
}
