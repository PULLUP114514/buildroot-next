/* Shared by epnbmc and the D1s UI. An ACK retires every preceding record. */
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>
#include <zlib.h>

enum pass_result { PASS_OK, PASS_RETRY, PASS_INVALID_BODY };

static inline uint16_t pass_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xffffu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint16_t)data[i] << 8;
        for (unsigned b = 0; b < 8; ++b)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
    }
    return crc;
}

/* Only a complete, CRC-checked frame can be classified as permanently bad.
 * An incomplete transport reply or an unavailable inflater must be retried. */
static inline enum pass_result pass_decode_body(const uint8_t *frame, size_t len,
                                                uint8_t body[468])
{
    if (len < 14 || len > 480 || frame[0] != 2 || (frame[1] & ~3u) ||
        !memcmp(frame + 2, (uint8_t[8]){0}, 8))
        return PASS_RETRY;
    uint16_t crc = pass_crc16(frame, len - 2);
    if (crc != (frame[len - 2] | (frame[len - 1] << 8))) return PASS_RETRY;

    size_t size = len - 12;
    if (frame[1] & 2u) {
        z_stream zs = {0};
        if (inflateInit2(&zs, -15) != Z_OK) return PASS_RETRY;
        zs.next_in = (Bytef *)(frame + 10);
        zs.avail_in = (uInt)size;
        zs.next_out = body;
        zs.avail_out = 468;
        int rc = inflate(&zs, Z_FINISH);
        size = zs.total_out;
        bool trailing = zs.avail_in != 0;
        if (inflateEnd(&zs) != Z_OK) return PASS_RETRY;
        if (rc == Z_DATA_ERROR || rc == Z_BUF_ERROR || rc == Z_NEED_DICT)
            return PASS_INVALID_BODY;
        if (rc != Z_STREAM_END) return PASS_RETRY;
        if (trailing) return PASS_INVALID_BODY;
    } else {
        memcpy(body, frame + 10, size);
    }

    if (size < 5 || body[0] > 1 || !body[1] || body[1] > 48 || body[2] > 240 ||
        size != 3u + body[1] + body[2] + (body[0] ? 264u : 2u))
        return PASS_INVALID_BODY;
    return PASS_OK;
}

/* Serialize both clients across pop, read/modify/write and the following ACK. */
static inline int pass_lock_store(const char *path)
{
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd >= 0 && flock(fd, LOCK_EX)) {
        close(fd);
        return -1;
    }
    return fd;
}

static inline bool pass_publish(FILE *out, bool ok, const char *tmp, const char *path, int dir)
{
    ok = ok && !ferror(out) && !fflush(out) && !fsync(fileno(out));
    if (!fclose(out) && ok && !renameat(dir, tmp, dir, path)) return fsync(dir) == 0;
    unlinkat(dir, tmp, 0);
    return false;
}

/* Retain the last 64 rejected frames separately from the inbox. Prepend
 * atomically, excluding a previous copy if this batch is being retried. */
static inline bool pass_quarantine(int dir, uint32_t seq, uint32_t ts,
                                   const uint8_t *frame, size_t len)
{
    if (len > 480) return false;
    const char *path = "rejected.jsonl", *tmp = "rejected.jsonl.tmp";
    int fd = openat(dir, tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    FILE *out = fdopen(fd, "w");
    if (!out) { close(fd); unlinkat(dir, tmp, 0); return false; }

    char row[1088], line[sizeof(row)];
    int pos = snprintf(row, sizeof(row), "{\"seq\":%u,\"ts\":%u,\"reason\":\"invalid-body\",\"frame\":\"", seq, ts);
    for (size_t i = 0; i < len; ++i) pos += snprintf(row + pos, 3, "%02x", frame[i]);
    strcpy(row + pos, "\"}\n");
    bool ok = fputs(row, out) >= 0;

    fd = openat(dir, path, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        FILE *in = fdopen(fd, "r");
        if (!in) { close(fd); ok = false; }
        else {
            int kept = 1;
            while (ok && kept < 64 && fgets(line, sizeof(line), in)) {
                if (!strcmp(line, row)) continue;
                ok = fputs(line, out) >= 0;
                ++kept;
            }
            if (ferror(in)) ok = false;
            if (fclose(in)) ok = false;
        }
    } else if (errno != ENOENT) ok = false;
    return pass_publish(out, ok, tmp, path, dir);
}
