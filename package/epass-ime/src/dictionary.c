#define _DEFAULT_SOURCE
#include "engine.h"
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef IME_DICTIONARY
#define IME_DICTIONARY "/usr/share/epass-ime/words.bin"
#endif

enum { BUCKETS = 23 * 64, HEADER = 8 + 4 * (BUCKETS + 1) };

static uint32_t read24(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16;
}

static uint32_t read32(const uint8_t *p)
{
    return read24(p) | (uint32_t)p[3] << 24;
}

void ime_dictionary_close(ime_engine_t *s)
{
    if (s->dictionary) munmap((void *)s->dictionary, s->dictionary_size);
    s->dictionary = NULL;
    s->dictionary_size = 0;
    s->tried_dictionary = false;
}

static void open_dictionary(ime_engine_t *s)
{
    s->tried_dictionary = true;
    int fd = open(IME_DICTIONARY, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    struct stat st;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size >= HEADER && st.st_size <= 0xffffff) {
        const uint8_t *p = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (p != MAP_FAILED) {
            if (!memcmp(p, "EPI1", 4) && read32(p+4) == (uint32_t)st.st_size) {
                s->dictionary = p;
                s->dictionary_size = st.st_size;
                madvise((void *)p, st.st_size, MADV_RANDOM);
            } else munmap((void *)p, st.st_size);
        }
    }
    close(fd);
}

static bool decode(const uint8_t *p, unsigned n, char *out)
{
    if (!n || n > 10) return false;
    for (; n; --n, p += 2) {
        unsigned c = p[0] | p[1] << 8;
        if (c < 32 || (c >= 0xd800 && c <= 0xdfff)) return false;
        if (c < 128) {
            *out++ = c;
        } else {
            if (c >= 2048) {
                *out++ = 0xe0 | (c >> 12);
                *out++ = 0x80 | ((c >> 6) & 63);
            } else *out++ = 0xc0 | (c >> 6);
            *out++ = 0x80 | (c & 63);
        }
    }
    *out = 0;
    return true;
}

void ime_dictionary_lookup(ime_engine_t *s, void (*add)(ime_engine_t *, const char *))
{
    size_t n = strlen(s->code);
    if (!n || n > 23 || s->lang != CHINESE || s->config.password || s->config.mode == IME_HID) return;
    unsigned bucket = s->code[0] - '2';
    if (n > 1) bucket = bucket * 8 + s->code[1] - '2';
    bucket += (n-1)*64;
    if (bucket >= BUCKETS) return;
    if (!s->tried_dictionary) open_dictionary(s);
    const uint8_t *base = s->dictionary;
    if (!base) return;
    const uint8_t *dir = base + 8 + 4*bucket;
    size_t start = read32(dir), end = read32(dir+4), data = read32(base+HEADER-4);
    if (start < HEADER || start >= end || end > data || data >= s->dictionary_size) return;

    // The suffix is big-endian so its packed bytes retain numeric order.
    uint64_t suffix = 0;
    for (size_t i = 2; i < n; i++) suffix = suffix * 8 + (s->code[i]-'2');
    size_t width = n > 2 ? ((n-2)*3+7)/8 : 0;
    uint8_t key[8] = {0};
    for (size_t i = 0; i < width; i++) key[width-1-i] = suffix >> (8*i);
    size_t stride = width+3, lo = 0, hi = (end-start)/stride;
    while (lo < hi) {
        size_t mid = lo + (hi-lo)/2;
        const uint8_t *entry = base + start + mid*stride;
        int cmp = memcmp(entry, key, width);
        if (cmp < 0) lo = mid+1;
        else if (cmp > 0) hi = mid;
        else {
            size_t pos = data + read24(entry+width);
            if (pos >= s->dictionary_size) return;
            unsigned count = base[pos++];
            while (count-- && pos < s->dictionary_size) {
                unsigned chars = base[pos++];
                char word[32];
                if (pos + 2*chars > s->dictionary_size || !decode(base+pos, chars, word)) return;
                add(s, word);
                pos += 2*chars;
            }
            return;
        }
    }
}
