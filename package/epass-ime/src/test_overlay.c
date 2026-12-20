#include "epass_ime.h"
#include <assert.h>
#include <lvgl.h>
#include <stdio.h>
#include <string.h>

static uint16_t fb[1280][720];
static unsigned flushes, done;
static unsigned keys;

static bool direct(void *ctx, ime_event_t event, const char *text)
{
    (void)ctx;
    assert(event == IME_TEXT && !strcmp(text,"a"));
    keys++;
    return true;
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;
    flushes++;
    lv_display_flush_ready(display);
}

static bool output(void *ctx, ime_event_t event, const char *text)
{
    (void)ctx;
    assert(event == IME_DONE && !strcmp(text,"明日方舟"));
    done++;
    return true;
}

static uint32_t stamp;
static struct { ime_frame_fn capture; ime_tick_fn capture_tick; } input;

static void gesture(int x, int delta, int ms)
{
    input.capture(true,x,1,stamp);
    stamp += ms;
    input.capture(true,x+delta,1,stamp);
    input.capture(false,0,0,stamp+20);
    stamp += 50;
}

int main(int argc, char **argv)
{
    lv_init();
    lv_display_t *display = lv_display_create(720,1280);
    lv_display_set_color_format(display,LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(display,flush);
    lv_display_set_buffers(display,fb,NULL,sizeof(fb),LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_obj_set_style_bg_color(lv_screen_active(),lv_color_hex(0x182531),0);
    ime_config_t config = {.title="视频搜索",.limit=96,.output=output,
                           .theme=argc>2 && strcmp(argv[2],"dark") ? IME_LONE : IME_SABLE};
    assert(epass_ime_bind(&input.capture,&input.capture_tick,&config));
    if (argc > 3) {
        lv_refr_now(display);
        FILE *file = fopen(argv[3],"wb");
        assert(file && fwrite(fb,1,sizeof(fb),file)==sizeof(fb));
        fclose(file);
    }
    gesture(640,0,70);
    gesture(640,-110,70);
    gesture(128,110,70);
    gesture(896,-110,70);
    input.capture(true,384,1,stamp);
    input.capture_tick(stamp+230);
    lv_refr_now(display);
    assert(flushes);
    if (argc > 1) {
        FILE *file = fopen(argv[1],"wb");
        assert(file && fwrite(fb,1,sizeof(fb),file)==sizeof(fb));
        fclose(file);
    }
    input.capture(true,265,1,stamp+250);
    input.capture(false,0,0,stamp+270);
    stamp += 300;
    gesture(896,110,60);
    assert(done==1 && !epass_ime_active() && !input.capture && !input.capture_tick);
    lv_refr_now(display);
    lv_display_delete(display);
    display = lv_display_create(720,912);
    lv_display_set_color_format(display,LV_COLOR_FORMAT_ARGB8888);
    lv_display_set_flush_cb(display,flush);
    static uint32_t popup[912][720];
    lv_display_set_buffers(display,popup,NULL,sizeof(popup),LV_DISPLAY_RENDER_MODE_DIRECT);
    config.mode = IME_HID;
    config.output = direct;
    config.title = "投屏 · HID";
    assert(epass_ime_bind(&input.capture,&input.capture_tick,&config));
    assert(!epass_ime_bind(&input.capture,&input.capture_tick,&config));
    gesture(128,0,60);
    gesture(128,0,60);
    lv_refr_now(display);
    assert(keys==1);
    input.capture(true,384,1,stamp);
    epass_ime_close();
    assert(!input.capture && !input.capture_tick && !epass_ime_active());
    config.mode = IME_TERMINAL;
    assert(epass_ime_bind(&input.capture,&input.capture_tick,&config));
    input.capture(false,0,0,stamp+60);
    assert(keys==1);
    epass_ime_close();
    lv_display_delete(display);
    lv_deinit();
    puts("ime overlay ok");
}
