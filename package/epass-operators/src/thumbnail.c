#include "thumbnail.h"
#include <errno.h>
#include <jpeglib.h>
#include <limits.h>
#include <png.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define OPERATOR_SIDE 96
#define MAX_THUMB_SIDE 240
#define DIMENSION_LIMIT 4096

struct pixel { uint32_t rgb[3], count; };
struct raster {
    unsigned w, h, source_w, source_h;
    struct pixel *pixels;
    unsigned char row[DIMENSION_LIMIT * 4];
};

static int dimensions(struct raster *r, unsigned w, unsigned h, unsigned side_limit)
{
    if (!side_limit || side_limit > MAX_THUMB_SIDE) return EINVAL;
    if (!w || !h || w > DIMENSION_LIMIT || h > DIMENSION_LIMIT) return EFBIG;
    unsigned side = w > h ? w : h;
    r->source_w = w;
    r->source_h = h;
    r->w = side <= side_limit ? w : (w * side_limit + side / 2) / side;
    r->h = side <= side_limit ? h : (h * side_limit + side / 2) / side;
    if (!r->w) r->w = 1;
    if (!r->h) r->h = 1;
    r->pixels = calloc((size_t)r->w * r->h, sizeof(*r->pixels));
    return r->pixels ? 0 : ENOMEM;
}

static void sample(struct raster *r, unsigned x, unsigned y, const unsigned char *rgb, unsigned alpha)
{
    struct pixel *p = &r->pixels[(y * r->h / r->source_h) * r->w + x * r->w / r->source_w];
    ++p->count;
    for (unsigned i = 0; i < 3; ++i)
        p->rgb[i] += (rgb[i] * alpha + 255 * (255 - alpha) + 127) / 255;
}

struct jpeg_error { struct jpeg_error_mgr manager; jmp_buf jump; };
static void jpeg_failed(j_common_ptr c) { longjmp(((struct jpeg_error *)c->err)->jump, 1); }

static int decode_jpeg_common(struct jpeg_decompress_struct *c, unsigned side_limit, struct raster *r)
{
    jpeg_read_header(c, TRUE);
    int err = dimensions(r, c->image_width, c->image_height, side_limit);
    if (!err) {
        unsigned longer = c->image_width > c->image_height ? c->image_width : c->image_height;
        c->scale_num = 1;
        c->scale_denom = longer >= side_limit * 8 ? 8 : longer >= side_limit * 4 ? 4 : longer >= side_limit * 2 ? 2 : 1;
        c->out_color_space = JCS_RGB;
        jpeg_start_decompress(c);
        r->source_w = c->output_width;
        r->source_h = c->output_height;
        /* libjpeg rounds the scaled dimensions up, so every destination bin has at least one pixel. */
        if (r->w > c->output_width) r->w = c->output_width;
        if (r->h > c->output_height) r->h = c->output_height;
        while (c->output_scanline < c->output_height) {
            unsigned y = c->output_scanline;
            JSAMPROW row = r->row;
            if (jpeg_read_scanlines(c, &row, 1) != 1) { err = EBADMSG; break; }
            for (unsigned x = 0; x < c->output_width; ++x) sample(r, x, y, row + 3 * x, 255);
        }
        if (!err) jpeg_finish_decompress(c);
    }
    return err;
}

static int decode_jpeg(const unsigned char *data, size_t length, unsigned side_limit, struct raster *r)
{
    struct jpeg_decompress_struct c = {0};
    struct jpeg_error error;
    c.err = jpeg_std_error(&error.manager);
    error.manager.error_exit = jpeg_failed;
    if (setjmp(error.jump)) { jpeg_destroy_decompress(&c); return EBADMSG; }
    jpeg_create_decompress(&c);
    /* Progressive JPEGs can otherwise allocate a coefficient array for the entire source. */
    c.mem->max_memory_to_use = 2 * 1024 * 1024;
    jpeg_mem_src(&c, data, length);
    int err = decode_jpeg_common(&c, side_limit, r);
    jpeg_destroy_decompress(&c);
    return err;
}

static int decode_jpeg_stream(FILE *in, unsigned side_limit, struct raster *r)
{
    struct jpeg_decompress_struct c = {0};
    struct jpeg_error error;
    c.err = jpeg_std_error(&error.manager);
    error.manager.error_exit = jpeg_failed;
    if (setjmp(error.jump)) { jpeg_destroy_decompress(&c); return EBADMSG; }
    jpeg_create_decompress(&c);
    c.mem->max_memory_to_use = 2 * 1024 * 1024;
    jpeg_stdio_src(&c, in);
    int err = decode_jpeg_common(&c, side_limit, r);
    jpeg_destroy_decompress(&c);
    return err;
}

struct png_input { const unsigned char *data; size_t left; };
static void png_bytes(png_structp p, png_bytep to, png_size_t n)
{
    struct png_input *input = png_get_io_ptr(p);
    if (n > input->left) png_error(p, "short PNG");
    memcpy(to, input->data, n);
    input->data += n; input->left -= n;
}

static int decode_png_common(png_structp p, png_infop info, unsigned side_limit, struct raster *r)
{
    png_set_user_limits(p, DIMENSION_LIMIT, DIMENSION_LIMIT);
    png_set_chunk_malloc_max(p, 65536);
    png_read_info(p, info);
    unsigned w = png_get_image_width(p, info), h = png_get_image_height(p, info);
    int err = dimensions(r, w, h, side_limit);
    if (!err) {
        int type = png_get_color_type(p, info), depth = png_get_bit_depth(p, info);
        if (depth == 16) png_set_strip_16(p);
        if (type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(p);
        if (depth < 8 && type == PNG_COLOR_TYPE_GRAY) png_set_expand_gray_1_2_4_to_8(p);
        if (png_get_valid(p, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(p);
        else if (!(type & PNG_COLOR_MASK_ALPHA)) png_set_add_alpha(p, 255, PNG_FILLER_AFTER);
        if (!(type & PNG_COLOR_MASK_COLOR)) png_set_gray_to_rgb(p);
        int interlaced = png_get_interlace_type(p, info) == PNG_INTERLACE_ADAM7;
        png_read_update_info(p, info);
        if (png_get_channels(p, info) != 4) png_error(p, "unexpected PNG channels");
        /* Read Adam7 passes directly to avoid allocating a full decoded source image. */
        for (int pass = 0; pass < (interlaced ? 7 : 1); ++pass) {
            unsigned rows = interlaced ? PNG_PASS_ROWS(h, pass) : h;
            unsigned cols = interlaced ? PNG_PASS_COLS(w, pass) : w;
            if (!cols) continue;
            for (unsigned row = 0; row < rows; ++row) {
                png_read_row(p, r->row, NULL);
                unsigned y = interlaced ? PNG_ROW_FROM_PASS_ROW(row, pass) : row;
                for (unsigned col = 0; col < cols; ++col) {
                    unsigned x = interlaced ? PNG_COL_FROM_PASS_COL(col, pass) : col;
                    sample(r, x, y, r->row + col * 4, r->row[col * 4 + 3]);
                }
            }
        }
        png_read_end(p, info);
    }
    return err;
}

static int decode_png(const unsigned char *data, size_t length, unsigned side_limit, struct raster *r)
{
    struct png_input input = {data, length};
    png_structp p = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!p) return ENOMEM;
    png_infop info = png_create_info_struct(p);
    if (!info) { png_destroy_read_struct(&p, NULL, NULL); return ENOMEM; }
    if (setjmp(png_jmpbuf(p))) { png_destroy_read_struct(&p, &info, NULL); return EBADMSG; }
    png_set_read_fn(p, &input, png_bytes);
    int err = decode_png_common(p, info, side_limit, r);
    png_destroy_read_struct(&p, &info, NULL);
    return err;
}

static int decode_png_stream(FILE *in, unsigned side_limit, struct raster *r)
{
    png_structp p = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!p) return ENOMEM;
    png_infop info = png_create_info_struct(p);
    if (!info) { png_destroy_read_struct(&p, NULL, NULL); return ENOMEM; }
    if (setjmp(png_jmpbuf(p))) { png_destroy_read_struct(&p, &info, NULL); return EBADMSG; }
    png_init_io(p, in);
    int err = decode_png_common(p, info, side_limit, r);
    png_destroy_read_struct(&p, &info, NULL);
    return err;
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int decode_bmp_stream(FILE *in, unsigned side_limit, struct raster *r)
{
    unsigned char hdr[54];
    if (fread(hdr, 1, sizeof(hdr), in) != sizeof(hdr)) return EBADMSG;
    uint32_t offset = le32(hdr + 10), dib = le32(hdr + 14), comp = le32(hdr + 30);
    int32_t raw_w = (int32_t)le32(hdr + 18), raw_h = (int32_t)le32(hdr + 22);
    uint16_t planes = (uint16_t)hdr[26] | ((uint16_t)hdr[27] << 8);
    uint16_t bpp = (uint16_t)hdr[28] | ((uint16_t)hdr[29] << 8);
    if (dib < 40 || planes != 1 || comp != 0 || (bpp != 24 && bpp != 32)) return ENOTSUP;
    if (raw_w <= 0 || raw_h == 0 || raw_h == INT32_MIN || offset < 14u + dib) return EBADMSG;
    bool top_down = raw_h < 0;
    unsigned w = (unsigned)raw_w, h = (unsigned)(top_down ? -raw_h : raw_h);
    int err = dimensions(r, w, h, side_limit);
    if (err) return err;
    size_t bytes_pp = bpp / 8;
    size_t stride = (w * bytes_pp + 3u) & ~3u;
    if (fseek(in, (long)offset, SEEK_SET) != 0) return EBADMSG;
    for (unsigned row = 0; row < h; ++row) {
        if (fread(r->row, 1, stride, in) != stride) return EBADMSG;
        unsigned y = top_down ? row : (h - 1 - row);
        for (unsigned x = 0; x < w; ++x) {
            const unsigned char *px = r->row + x * bytes_pp;
            unsigned char rgb[3] = {px[2], px[1], px[0]};
            sample(r, x, y, rgb, 255);
        }
    }
    return 0;
}

static int encode(struct raster *r, FILE *out)
{
    struct jpeg_compress_struct c = {0};
    struct jpeg_error error;
    c.err = jpeg_std_error(&error.manager);
    error.manager.error_exit = jpeg_failed;
    if (setjmp(error.jump)) { jpeg_destroy_compress(&c); return EIO; }
    jpeg_create_compress(&c);
    jpeg_stdio_dest(&c, out);
    c.image_width = r->w; c.image_height = r->h;
    c.input_components = 3; c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, 80, TRUE);
    jpeg_start_compress(&c, TRUE);
    while (c.next_scanline < c.image_height) {
        for (unsigned x = 0; x < r->w; ++x) {
            struct pixel *p = &r->pixels[c.next_scanline * r->w + x];
            if (!p->count) { jpeg_destroy_compress(&c); return EBADMSG; }
            for (unsigned i = 0; i < 3; ++i) r->row[x * 3 + i] = (p->rgb[i] + p->count / 2) / p->count;
        }
        JSAMPROW row = r->row;
        jpeg_write_scanlines(&c, &row, 1);
    }
    jpeg_finish_compress(&c);
    jpeg_destroy_compress(&c);
    return 0;
}

int operator_thumbnail(const unsigned char *data, size_t length, FILE *out)
{
    struct raster *r = calloc(1, sizeof(*r));
    if (!r) return ENOMEM;
    int err = ENOTSUP;
    if (length >= 8 && !png_sig_cmp(data, 0, 8)) err = decode_png(data, length, OPERATOR_SIDE, r);
    else if (length >= 2 && data[0] == 0xff && data[1] == 0xd8) err = decode_jpeg(data, length, OPERATOR_SIDE, r);
    if (!err) err = encode(r, out);
    free(r->pixels);
    free(r);
    return err;
}

int image_thumbnail_stream(FILE *in, unsigned max_side, FILE *out)
{
    unsigned char sig[8];
    size_t n = fread(sig, 1, sizeof(sig), in);
    if (fseek(in, 0, SEEK_SET) != 0) return EIO;
    struct raster *r = calloc(1, sizeof(*r));
    if (!r) return ENOMEM;
    int err = ENOTSUP;
    if (n >= 8 && !png_sig_cmp(sig, 0, 8)) err = decode_png_stream(in, max_side, r);
    else if (n >= 2 && sig[0] == 0xff && sig[1] == 0xd8) err = decode_jpeg_stream(in, max_side, r);
    else if (n >= 2 && sig[0] == 'B' && sig[1] == 'M') err = decode_bmp_stream(in, max_side, r);
    if (!err) err = encode(r, out);
    free(r->pixels);
    free(r);
    return err;
}
