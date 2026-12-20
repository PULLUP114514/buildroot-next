#include "engine.h"
#include "epass_touch_layout.h"
#include <lvgl.h>
#include <stdio.h>
#include <string.h>

enum {
    ROW_STEP = EPASS_TOUCH_HEIGHT / 4,
    PANEL_TOP = EPASS_TOUCH_TOP + EPASS_TOUCH_HEIGHT + 8
};

static ime_engine_t ime;
static struct {
    struct { lv_color_t bg, surface, text, neutral, muted, accent, touch, on_accent; } ui;
    lv_obj_t *root, *row[4], *number[4], *name[4], *up[4], *down[4];
    lv_obj_t *title, *mode, *text, *choices, *hint, *counter, *code, *menu;
    lv_obj_t *track, *fill, *extra, *point;
    lv_font_t *body, *head;
    ime_frame_fn *frame;
    ime_tick_fn *tick;
    int width, height, progress, pos;
    uint32_t released;
    bool light, visible, dirty;
} view;

static int px(int x) { return x*view.width/360; }

#ifndef IME_FONT
#define IME_FONT "/usr/share/fonts/epass/SourceHanSansSC-Regular.otf"
#endif

static bool light_theme(void)
{
    /* D1s 上 epass_cfg.bin v4 的磁盘前缀，止于 theme_id，不读取进程锁或尾部填充。 */
    uint64_t magic;
    uint32_t version;
    uint8_t theme;
    FILE *file = fopen("/root/.epass/epass_cfg.bin", "rb");
    if (!file) return false;
    bool light = fread(&magic, sizeof(magic), 1, file) == 1 &&
                 magic == UINT64_C(0x45504153434f4e46) &&
                 fread(&version, sizeof(version), 1, file) == 1 && version == 4 &&
                 fseek(file, 32, SEEK_SET) == 0 && fread(&theme, 1, 1, file) == 1 && theme == 1;
    fclose(file);
    return light;
}

static void palette(bool light)
{
    view.ui.bg = lv_color_hex(light ? 0xf3ede2 : 0x0a0d13);
    view.ui.surface = lv_color_hex(light ? 0xfbf8f2 : 0x0f131b);
    view.ui.text = lv_color_hex(light ? 0x14130f : 0xeef1f5);
    view.ui.neutral = lv_color_hex(light ? 0xbdb6a6 : 0x2f3a4e);
    view.ui.muted = lv_color_hex(light ? 0x6b665a : 0x68768a);
    view.ui.accent = lv_color_hex(light ? 0xe8722a : 0xffa11f);
    view.ui.on_accent = lv_color_hex(0x14130f);
    view.ui.touch = lv_color_hex(light ? 0xfbf8f2 : 0x3f9dff);
    view.light = light;
}

static void line(lv_event_t *e, lv_color_t color, int x, int y, int x2, int y2, int width, int opacity)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.p1 = (lv_point_precise_t){x,y};
    d.p2 = (lv_point_precise_t){x2,y2};
    d.width = width;
    d.color = color;
    d.opa = opacity;
    lv_draw_line(lv_event_get_layer(e),&d);
}

static void decoration(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(obj,&a);
    if (!lv_obj_get_style_border_width(obj,0) || lv_obj_get_height(obj)>px(ROW_STEP)) {
        int y = LV_MAX(a.y1,a.y2-px(96));
        for (int x = a.x1+px(16); x<a.x2; x+=px(16))
            line(e,view.ui.neutral,x,y,x,a.y2,1,110);
        for (int h = a.y2-px(16); h>y; h-=px(16))
            line(e,view.ui.neutral,a.x1,h,a.x2,h,1,110);
    }
    // 设备精简字体不含方向箭头。
    for (int r = 0; r < 4; r++) {
        if (obj != view.row[r]) continue;
        for (int dir = -1; dir <= 1; dir+=2) {
            if (!*lv_label_get_text(dir<0 ? view.up[r] : view.down[r])) continue;
            int x = a.x1+px(119), y = a.y1+px(dir<0 ? 10 : 51);
            line(e,view.ui.text,x,y,x,y-dir*px(12),px(1),255);
            for (int side = -1; side<=1; side+=2)
                line(e,view.ui.text,x,y,x+side*px(4),y-dir*px(4),px(1),255);
        }
    }
}

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t color)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o,LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(o,color,0);
    lv_obj_set_style_bg_opa(o,LV_OPA_COVER,0);
    lv_obj_set_pos(o,px(x),px(y));
    lv_obj_set_size(o,px(w),px(h));
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, int x, int y, int w, bool large)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l,large ? view.head : view.body,0);
    lv_obj_set_style_text_color(l,view.ui.text,0);
    lv_label_set_long_mode(l,LV_LABEL_LONG_CLIP);
    lv_obj_set_pos(l,px(x),px(y));
    lv_obj_set_width(l,px(w));
    lv_label_set_text(l,"");
    return l;
}

static void paint(void)
{
    static const int up[] = {-1,8,5,7}, down[] = {1,3,9,IME_FINISH};
    static const char *panels[] = {"","选字母","功能","控制键","符号","选词"};
    static const char *languages[] = {"中文拼音","abc","数字"};
    ime_options(&ime);
    bool preview = ime.preview;
    const char *mode = ime.panel != BASE ? panels[ime.panel] :
        ime.lang == ENGLISH && ime.upper ? "ABC" : languages[ime.lang];
    lv_label_set_text(view.mode,preview ? (*ime.code ? "选词" : "快捷符号") : mode);
    for (int r = 0; r < 4; r++) {
        bool focus = ime.down && !ime.fired && r == (preview ? 1 : ime.origin/256);
        lv_obj_set_style_bg_color(view.row[r],focus ? (view.light ? view.ui.accent : view.ui.surface) : view.ui.bg,0);
        lv_obj_set_style_border_width(view.row[r],focus ? px(2) : 0,0);
        int index = preview ? ime.selected+r-1 : r;
        const char *name = preview ? ime_item(&ime,index) : ime.options[r*2];
        const char *a = preview || up[r]<0 ? "" : ime.options[up[r]];
        const char *b = preview || down[r]<0 ? "" : ime.options[down[r]];
        if (preview && !*name) lv_label_set_text(view.number[r],"");
        else lv_label_set_text_fmt(view.number[r],"%02d",index+1);
        lv_obj_set_width(view.name[r],px(preview ? 150 : 76));
        lv_label_set_text(view.name[r],name);
        lv_label_set_text(view.up[r],a);
        lv_label_set_text(view.down[r],b);
        lv_obj_invalidate(view.row[r]);
    }
    if (view.text) {
        size_t n = strlen(ime.text);
        char masked[IME_CAP];
        const char *p = ime.text;
        if (ime.config.password) {
            memset(masked,'*',n);
            masked[n] = 0;
            p = masked;
        }
        if (n > 96) {
            p += n-96;
            while ((*p&0xc0)==0x80) ++p;
        }
        while (*p) {
            lv_point_t size;
            lv_text_get_size(&size,p,view.head,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
            if (size.x <= px(286)) break;
            ++p;
            while ((*p&0xc0)==0x80) ++p;
        }
        lv_label_set_text_fmt(view.text,"%s|",p);
        lv_label_set_text_fmt(view.counter,"%u / %u 字节",(unsigned)n,(unsigned)ime.config.limit);
    }
    if (preview) lv_label_set_text_fmt(view.code,"%d / %d",ime.selected+1,*ime.code ? ime.count : 10);
    else if (*ime.code) lv_label_set_text_fmt(view.code,"拼音  %s",ime.code);
    else lv_label_set_text(view.code,"");
    char choices[256] = "";
    if (preview || *ime.code) {
        int idx = preview ? ime.selected : 0;
        for (int i = idx; i < idx+6; i++) {
            const char *v = ime_item(&ime,i);
            if (!*v) break;
            strcat(choices,i == idx ? "› " : "   ");
            strcat(choices,v);
        }
    }
    bool idle = ime.panel == BASE && !preview && !*ime.code;
    if (idle && view.text) strcpy(choices,"轻触选大字，短滑选小字");
    if (idle && !view.text && ime.lang == ENGLISH) strcpy(choices,"先选字母组，再轻触选字母");
    lv_label_set_text(view.choices,choices);
    if (view.menu) lv_label_set_text(view.menu,idle ? "按住滑选符号 · 长按菜单" : "");
    const char *hint = ime.notice ? ime.notice :
        ime.picking ? "松手输入" :
        preview ? (*ime.code ? "上下滑动选词 · 继续长按打开菜单" : "上下滑动选符号 · 继续长按打开菜单") :
        ime.moved && ime.down ? (ime.key >= 0 && *ime.options[ime.key] ? ime.options[ime.key] : "松手取消") :
        ime.panel == FUNCTION || ime.panel == CONTROL ?
            (view.text ? "第 3 段下滑取消 · 长按返回" : "第 3 段下滑退出 · 长按返回") :
        ime.panel == LETTER ? "轻触选择字母 · 长按返回" :
        ime.panel != BASE ? "轻触或短滑选择 · 长按返回" :
        *ime.code ? (ime.count ? "第 2 段上滑输入首选词 · 按住滑选" : "继续输入拼音或退格") :
        !view.text ? "轻触大字 · 短滑小字 · 长按菜单" :
        ime.lang == ENGLISH ? "先选字母组，再轻触选字母" :
        ime.lang == CHINESE && !*ime.text ? "简拼示例  明日方舟  M R F Z" :
        "第 4 段下滑完成输入";
    lv_label_set_text(view.hint,hint);
    ime.dirty = false;
    view.dirty = true;
}

static void update(uint32_t now)
{
    if (ime.closed) { epass_ime_close(); return; }
    if (ime.dirty) paint();
    if (view.visible && !ime.down) {
        uint32_t elapsed = now-view.released;
        view.visible = elapsed < 90;
        if (view.visible) lv_obj_set_style_opa(view.track,255-elapsed*255/90,0);
        else lv_obj_add_flag(view.track,LV_OBJ_FLAG_HIDDEN);
        view.dirty = true;
    } else if (!view.visible && ime.down) {
        view.visible = true;
        lv_obj_remove_flag(view.track,LV_OBJ_FLAG_HIDDEN);
        view.dirty = true;
    }
    if (!ime.down) return;
    int height = px(EPASS_TOUCH_HEIGHT);
    int pos = ime.pos*px(EPASS_TOUCH_HEIGHT-EPASS_TOUCH_POINT)/1023;
    int progress = ime.moved ? 0 : (int)LV_MIN(now-ime.since,(uint32_t)IME_MENU_MS)*height/IME_PREVIEW;
    if (view.pos != pos || view.progress != progress) {
        view.pos = pos;
        view.progress = progress;
        lv_obj_set_y(view.point,pos);
        lv_obj_set_height(view.fill,LV_MIN(progress,height));
        lv_obj_set_height(view.extra,LV_MAX(progress-height,0));
        view.dirty = true;
    }
}

bool epass_ime_active(void) { return view.root != NULL; }
bool epass_ime_dirty(void)
{
    bool dirty = view.dirty;
    view.dirty = false;
    return dirty;
}

void epass_ime_close(void)
{
    ime_dictionary_close(&ime);
    if (view.frame) *view.frame = NULL;
    if (view.tick) *view.tick = NULL;
    if (view.root) lv_obj_delete(view.root);
    if (view.head) lv_freetype_font_delete(view.head);
    if (view.body) lv_freetype_font_delete(view.body);
    memset(&view,0,sizeof(view));
    memset(&ime,0,sizeof(ime));
    view.dirty = true;
}

bool epass_ime_open(const ime_config_t *config)
{
    if (view.root || !lv_display_get_default() || !ime_begin(&ime,config)) return false;
    view.width = lv_display_get_horizontal_resolution(NULL);
    view.height = lv_display_get_vertical_resolution(NULL);
    palette(config->theme == IME_SYSTEM ? light_theme() : config->theme == IME_LONE);
    view.body = lv_freetype_font_create(IME_FONT,LV_FREETYPE_FONT_RENDER_MODE_BITMAP,px(14),LV_FREETYPE_FONT_STYLE_NORMAL);
    view.head = lv_freetype_font_create(IME_FONT,LV_FREETYPE_FONT_RENDER_MODE_BITMAP,px(20),LV_FREETYPE_FONT_STYLE_NORMAL);
    if (!view.body || !view.head || view.height < px(config->mode == IME_EDIT ? 630 : 455)) {
        epass_ime_close();
        return false;
    }
    view.root = box(lv_layer_top(),0,0,360,config->mode == IME_EDIT ? 630 : 455,view.ui.bg);
    lv_obj_set_style_bg_opa(view.root,LV_OPA_TRANSP,0);
    for (int r = 0; r < 4; r++) {
        lv_obj_t *row = view.row[r] = box(view.root,152,EPASS_TOUCH_TOP+ROW_STEP*r,196,ROW_STEP-2,view.ui.bg);
        lv_obj_set_style_bg_opa(row,240,0);
        lv_obj_set_style_border_color(row,view.light ? view.ui.text : view.ui.accent,0);
        view.number[r] = label(row,9,22,30,false);
        lv_obj_set_style_text_color(view.number[r],view.ui.muted,0);
        view.name[r] = label(row,39,18,76,true);
        view.up[r] = label(row,130,6,62,false);
        view.down[r] = label(row,130,35,62,false);
        lv_obj_add_event_cb(row,decoration,LV_EVENT_DRAW_MAIN,NULL);
    }
    bool edit = config->mode == IME_EDIT;
    lv_obj_t *panel = box(view.root,12,PANEL_TOP,336,(edit ? 626 : 452)-PANEL_TOP,view.ui.surface);
    lv_obj_add_event_cb(panel,decoration,LV_EVENT_DRAW_MAIN,NULL);
    lv_obj_set_style_border_width(panel,px(1),0);
    lv_obj_set_style_border_color(panel,view.ui.neutral,0);
    view.title = label(panel,12,8,198,true);
    lv_label_set_text(view.title,config->title ? config->title : "文本编辑");
    view.mode = label(panel,224,12,96,false);
    lv_obj_set_style_text_align(view.mode,LV_TEXT_ALIGN_RIGHT,0);
    if (edit) {
        view.text = label(panel,12,52,308,true);
        view.menu = label(panel,12,244,198,false);
        view.counter = label(panel,210,244,110,false);
        lv_obj_set_style_text_align(view.counter,LV_TEXT_ALIGN_RIGHT,0);
    }
    view.code = label(panel,12,edit ? 104 : 37,308,false);
    view.choices = label(panel,12,edit ? 140 : 57,308,edit);
    lv_obj_set_style_text_color(view.choices,view.light ? view.ui.text : view.ui.accent,0);
    view.hint = label(panel,12,edit ? 205 : 79,308,false);
    view.track = box(view.root,350,EPASS_TOUCH_TOP,9,EPASS_TOUCH_HEIGHT,view.ui.touch);
    lv_obj_set_style_bg_opa(view.track,LV_OPA_TRANSP,0);
    lv_obj_set_style_bg_opa(box(view.track,2,0,5,EPASS_TOUCH_HEIGHT,view.ui.touch),64,0);
    view.fill = box(view.track,2,0,5,0,view.ui.touch);
    view.extra = box(view.track,2,0,5,0,view.ui.accent);
    lv_obj_set_align(view.fill,LV_ALIGN_BOTTOM_MID);
    lv_obj_set_align(view.extra,LV_ALIGN_BOTTOM_MID);
    lv_obj_set_x(view.fill,0);
    lv_obj_set_x(view.extra,0);
    view.point = box(view.track,0,0,9,EPASS_TOUCH_POINT,view.ui.touch);
    lv_obj_add_flag(view.track,LV_OBJ_FLAG_HIDDEN);
    paint();
    return true;
}

bool epass_ime_bind(ime_frame_fn *frame, ime_tick_fn *tick, const ime_config_t *config)
{
    if (!frame || !tick || *frame || *tick || !epass_ime_open(config)) return false;
    view.frame = frame;
    view.tick = tick;
    *frame = epass_ime_frame;
    *tick = epass_ime_tick;
    return true;
}

void epass_ime_frame(bool down, int x, unsigned flags, uint32_t ms)
{
    if (!view.root) return;
    bool pressed = ime.down;
    ime_frame(&ime,down,LV_CLAMP(0,x,1023),flags,ms);
    if (pressed && !ime.down) view.released = ms;
    if (!pressed && ime.down) lv_obj_set_style_opa(view.track,LV_OPA_COVER,0);
    update(ms);
}

void epass_ime_tick(uint32_t ms)
{
    if (!view.root || (!ime.down && !view.visible)) return;
    ime_tick(&ime,ms);
    update(ms);
}

void epass_ime_interrupt(void)
{
    if (view.root) epass_ime_frame(false,0,4,0);
}
