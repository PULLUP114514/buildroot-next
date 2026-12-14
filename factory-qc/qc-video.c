#include <linux/dma-buf.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include "qc-surface.h"
#include <srgnvdec/stream.h>

/* Keep the QC framebuffer scanning continuously, including between decoded frames. */
static int present(struct qc_surface *fb, struct vdec_frame *frame, uint32_t *signature)
{
    if (!frame->map || frame->rect_x || frame->rect_y || frame->rect_w != 480 ||
        frame->rect_h != 480 || frame->bytesperline < 480 ||
        frame->uv_offset < 479u * frame->bytesperline + 480 ||
        frame->uv_offset + 239UL * frame->bytesperline + 480 > frame->sizeimage)
        return -1;
    struct dma_buf_sync sync = { .flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
    if (ioctl(frame->dmabuf_fd, DMA_BUF_IOCTL_SYNC, &sync) < 0) return -1;
    const uint8_t *src = frame->map;
    uint32_t hash = 2166136261u;
    for (unsigned y = 0; y < 480; ++y) {
        const uint8_t *luma = src + y * frame->bytesperline;
        memcpy(fb->pixels+(400+y)*fb->pitch+120,luma,480);
        if (!(y % 16)) for (unsigned x=0; x<480; x+=16) hash=(hash^luma[x])*16777619u;
    }
    for (unsigned y=0;y<240;y++)
        memcpy(fb->pixels+fb->uv_offset+(200+y)*fb->pitch+120,
               src+frame->uv_offset+y*frame->bytesperline,480);
    sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
    *signature = hash;
    return ioctl(frame->dmabuf_fd, DMA_BUF_IOCTL_SYNC, &sync);
}

static long micros(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec*1000000L+t.tv_nsec/1000;
}

int qc_video(struct qc_surface *fb, char *detail, size_t capacity)
{
    struct srgnvdec_stream *stream = NULL;
    const struct srgnvdec_stream_info *info;
    unsigned decoded = 0, shown = 0, changes = 0;
    long decode_us=0, copy_us=0;
    uint32_t previous = 0;
    const char *stage = "open";
    int ok = 0;
    struct timespec start, next, end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    if (srgnvdec_stream_open(&stream, "/video.mp4", &info) < 0) goto done;
    stage = "format";
    if (info->codec != SRGNVDEC_STREAM_CODEC_H265 || info->display_width != 480 ||
        info->display_height != 480 || info->sample_count != 60 || info->reorder_depth)
        goto done;
    struct srgnvdec_stream_config cfg = {
        .capture_buffers = info->capture_buffers + 2, .output_buffers = 2,
        .output_buffer_size = info->max_au_size
    };
    struct vdec_transform identity = {0};
    stage = "cedrus";
    if (srgnvdec_stream_start(stream, &cfg) < 0 ||
        srgnvdec_stream_attach_pp(stream, &identity, 0) < 0) goto done;
    clock_gettime(CLOCK_MONOTONIC, &next);
    for (unsigned i = 0; i <= info->sample_count; ++i) {
        bool drain = i == info->sample_count;
        stage = "decode";
        if (!drain) {
            long tick=micros();
            if (srgnvdec_stream_decode_sample(stream, i, NULL, NULL) != SRGNVDEC_STREAM_OK)
                goto done;
            decode_us+=micros()-tick;
            decoded++;
        }
        int slot;
        while ((slot = srgnvdec_stream_next_output(stream, drain)) >= 0) {
            stage = "acquire";
            struct vdec_frame *frame = srgnvdec_stream_frame_acquire(stream, slot);
            if (!frame) goto done;
            clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
            stage = "framebuffer";
            uint32_t signature = 0;
            long tick=micros();
            int rc = present(fb, frame, &signature);
            copy_us+=micros()-tick;
            srgnvdec_stream_frame_release(stream, frame);
            if (rc < 0) goto done;
            if (shown && previous != signature) changes++;
            previous = signature;
            shown++;
            next.tv_nsec += 1000000000L / 24;
            if (next.tv_nsec >= 1000000000L) { next.tv_sec++; next.tv_nsec -= 1000000000L; }
        }
    }
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
    ok = decoded == 60 && shown == 60 && changes > 0;
    stage = ok ? "done" : "count";
done:
    clock_gettime(CLOCK_MONOTONIC, &end);
    if (stream) srgnvdec_stream_close(stream);
    long elapsed=(end.tv_sec-start.tv_sec)*1000L+(end.tv_nsec-start.tv_nsec)/1000000L;
    snprintf(detail, capacity, "HEVC 480x480 24fps decoded=%u displayed=%u changes=%u elapsed_ms=%ld decode_ms=%ld copy_ms=%ld stage=%s",
             decoded, shown, changes, elapsed, decode_us/1000, copy_us/1000, stage);
    return ok ? 0 : -1;
}
