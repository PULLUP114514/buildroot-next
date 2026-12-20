#include "epass_ime.h"
#include "engine.h"
#include <assert.h>
#include <lvgl.h>
#include <stdio.h>
#include <string.h>

static uint32_t stamp;
static uint16_t rows[32][720];

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;
    lv_display_flush_ready(display);
}

static bool output(void *ctx, ime_event_t event, const char *text)
{
    (void)ctx;
    (void)event;
    (void)text;
    return true;
}

static void sample(const char *phase)
{
    char line[512];
    unsigned rss=0, anon=0, mapped=0, resident=0, dirty=0, avail=0, swap=0;
    FILE *f = fopen("/proc/self/smaps_rollup","r");
    assert(f);
    while (fgets(line,sizeof(line),f)) {
        sscanf(line,"Rss: %u",&rss);
        sscanf(line,"Anonymous: %u",&anon);
        sscanf(line,"Swap: %u",&swap);
    }
    fclose(f);
    f = fopen("/proc/self/smaps","r");
    assert(f);
    bool dict = false;
    while (fgets(line,sizeof(line),f)) {
        unsigned long start, end;
        if (sscanf(line,"%lx-%lx",&start,&end)==2)
            dict = strstr(line,"/epass-ime/words.bin") != NULL;
        if (dict) {
            sscanf(line,"Size: %u",&mapped);
            sscanf(line,"Rss: %u",&resident);
            sscanf(line,"Private_Dirty: %u",&dirty);
        }
    }
    fclose(f);
    f = fopen("/proc/meminfo","r");
    assert(f);
    while (fgets(line,sizeof(line),f)) sscanf(line,"MemAvailable: %u",&avail);
    fclose(f);
    printf("%s rss=%u anon=%u swap=%u dict_size=%u dict_rss=%u dict_dirty=%u available=%u\n",
           phase,rss,anon,swap,mapped,resident,dirty,avail);
}

static void key(int x, int delta)
{
    epass_ime_frame(true,x,1,stamp);
    epass_ime_frame(true,x+delta,1,stamp+60);
    epass_ime_frame(false,0,0,stamp+80);
    stamp += 200;
    epass_ime_tick(stamp);
    lv_refr_now(NULL);
}

static void type(const char *digits)
{
    static const int pos[] = {128,128,384,384,640,640,896,896};
    static const int delta[] = {0,110,0,110,0,-110,0,-110};
    for (; *digits; ++digits) {
        int i = *digits-'2';
        assert(i >= 0 && i < 8);
        key(pos[i],delta[i]);
    }
}

static void engine_only(void)
{
    static ime_engine_t s;
    ime_config_t cfg = {.limit=96,.output=output};
    assert(ime_begin(&s,&cfg));
    sample("engine-init");
    for (unsigned i=0; i<4096; ++i) {
        unsigned value = i;
        for (int j=0; j<4; j++, value >>= 3) {
            static const int x[] = {128,128,384,384,640,640,896,896};
            static const int dy[] = {0,110,0,110,0,-110,0,-110};
            int k = value & 7;
            ime_frame(&s,true,x[k],1,stamp);
            ime_frame(&s,true,x[k]+dy[k],1,stamp+60);
            ime_frame(&s,false,0,0,stamp+80);
            stamp += 200;
        }
        if (!i) sample("engine-first");
        s.code[0] = 0;
    }
    sample("engine-4096");
    ime_dictionary_close(&s);
    sample("engine-closed");
}

int main(int argc, char **argv)
{
    setvbuf(stdout,NULL,_IONBF,0);
    if (argc == 2 && !strcmp(argv[1],"engine")) {
        engine_only();
        return 0;
    }
    lv_init();
    lv_display_t *display = lv_display_create(720,1280);
    lv_display_set_color_format(display,LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(display,flush);
    lv_display_set_buffers(display,rows,NULL,sizeof(rows),LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_refr_now(display);
    ime_config_t cfg = {.limit=96,.title="视频搜索",.output=output};
    sample("init");
    int passes = argc == 2 && !strcmp(argv[1],"once") ? 1 : 3;
    for (int pass=0; pass<passes; ++pass) {
        assert(epass_ime_open(&cfg));
        lv_refr_now(display);
        sample("open");
        type("768786");
        sample("search");
        for (int i=0; i<6; i++) key(640,110);
        static const char *words[] = {"6739","63648426744","3577","64426","74376",
            "54647664","94664486","7498426","96636","742653","94269426","94826"};
        for (size_t i=0; i<sizeof(words)/sizeof(*words); i++) {
            const char *word = words[i];
            type(word);
            for (size_t j=0; j<strlen(word); ++j) key(640,110);
        }
        sample("continuous");
        epass_ime_close();
        lv_refr_now(display);
        sample("closed");
    }
    cfg.password = true;
    assert(epass_ime_open(&cfg));
    type("22");
    sample("password");
    epass_ime_close();
    cfg.password = false;
    cfg.mode = IME_HID;
    assert(epass_ime_open(&cfg));
    type("22");
    sample("hid");
    epass_ime_close();
    lv_display_delete(display);
    lv_deinit();
}
