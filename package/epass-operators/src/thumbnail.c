#include "thumbnail.h"
#include <errno.h>
#include <jpeglib.h>
#include <png.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SIDE 96
#define DIMENSION_LIMIT 4096

struct pixel { uint32_t rgb[3], count; };
struct raster {
    unsigned w, h, source_w, source_h;
    struct pixel pixels[SIDE * SIDE];
    unsigned char row[DIMENSION_LIMIT * 4];
};

static int dimensions(struct raster *r, unsigned w, unsigned h)
{
    if (!w || !h || w > DIMENSION_LIMIT || h > DIMENSION_LIMIT) return EFBIG;
    unsigned side = w > h ? w : h;
    r->source_w = w;
    r->source_h = h;
    r->w = side <= SIDE ? w : (w * SIDE + side / 2) / side;
    r->h = side <= SIDE ? h : (h * SIDE + side / 2) / side;
    if (!r->w) r->w = 1;
    if (!r->h) r->h = 1;
    return 0;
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

static int decode_jpeg(const unsigned char *data, size_t length, struct raster *r)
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
    jpeg_read_header(&c, TRUE);
    int err = dimensions(r, c.image_width, c.image_height);
    if (!err) {
        unsigned longer = c.image_width > c.image_height ? c.image_width : c.image_height;
        c.scale_num = 1;
        c.scale_denom = longer >= SIDE * 8 ? 8 : longer >= SIDE * 4 ? 4 : longer >= SIDE * 2 ? 2 : 1;
        c.out_color_space = JCS_RGB;
        jpeg_start_decompress(&c);
        r->source_w = c.output_width;
        r->source_h = c.output_height;
        /* libjpeg rounds the scaled dimensions up, so every destination bin has at least one pixel. */
        if (r->w > c.output_width) r->w = c.output_width;
        if (r->h > c.output_height) r->h = c.output_height;
        while (c.output_scanline < c.output_height) {
            unsigned y = c.output_scanline;
            JSAMPROW row = r->row;
            if (jpeg_read_scanlines(&c, &row, 1) != 1) { err = EBADMSG; break; }
            for (unsigned x = 0; x < c.output_width; ++x) sample(r, x, y, row + 3 * x, 255);
        }
        if (!err) jpeg_finish_decompress(&c);
    }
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

static int decode_png(const unsigned char *data, size_t length, struct raster *r)
{
    struct png_input input = {data, length};
    png_structp p = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!p) return ENOMEM;
    png_infop info = png_create_info_struct(p);
    if (!info) { png_destroy_read_struct(&p, NULL, NULL); return ENOMEM; }
    if (setjmp(png_jmpbuf(p))) { png_destroy_read_struct(&p, &info, NULL); return EBADMSG; }
    png_set_read_fn(p, &input, png_bytes);
    png_set_user_limits(p, DIMENSION_LIMIT, DIMENSION_LIMIT);
    png_set_chunk_malloc_max(p, 65536);
    png_read_info(p, info);
    unsigned w = png_get_image_width(p, info), h = png_get_image_height(p, info);
    int err = dimensions(r, w, h);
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
    png_destroy_read_struct(&p, &info, NULL);
    return err;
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
    if (length >= 8 && !png_sig_cmp(data, 0, 8)) err = decode_png(data, length, r);
    else if (length >= 2 && data[0] == 0xff && data[1] == 0xd8) err = decode_jpeg(data, length, r);
    if (!err) err = encode(r, out);
    free(r);
    return err;
}
