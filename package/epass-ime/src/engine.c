#include "engine.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

static const struct { char syllable[7]; const char *chars; } pinyin[] = {
#include "pinyin.inc"
};
static const struct { const char *spelling, *word; } phrases[] = {
    {"ming ri fang zhou","明日方舟"}, {"luo de dao","罗德岛"}, {"bo shi","博士"},
    {"a mi ya","阿米娅"}, {"kai er xi","凯尔希"}, {"ke song","可颂"},
    {"zhong mo di","终末地"}, {"gan yuan","干员"}, {"gong lue","攻略"},
    {"ming ri","明日"}, {"fang zhou","方舟"}, {"ni hao","你好"},
    {"xie xie","谢谢"}, {"shi jie","世界"}, {"zai jian","再见"},
    {"dian zi tong xing zheng","电子通行证"}, {"tong xing zheng","通行证"},
    {"yin yue","音乐"}, {"shi pin","视频"}, {"ce shi","测试"},
    {"zhong guo","中国"}, {"wo","我"}, {"ni","你"}, {"hao","好"},
    {"shi","是"}, {"de","的"}, {"ta","他"}, {"ming","明"}, {"ma","吗"}
};
static const char *groups[] = {"ABC","DEF","GHI","JKL","MNO","PQRS","TUV","WXYZ"};
static const char *ascii = ".,!?@-_/:;~#$%&*+=()[]{}<>^|\\'\"\x60";
static const char *punct = "，。！？、：；～“”‘’（）《》【】";
static const char *quick_cn[] = {"，","。","！","？","、","：","；","～","空格","更多"};
static const char *quick_en[] = {".",",","!","?","@","-","_","/","空格","更多"};

static bool match(const char *code, const char *word, bool initials)
{
    bool first = true;
    for (; *word; word++) {
        if (*word == ' ') { first = true; continue; }
        if (!initials || first) {
            if (*code != "22233344455566677778889999"[*word-'a']) return false;
            ++code;
        }
        first = false;
    }
    return !*code;
}

static void add(ime_engine_t *s, const char *word)
{
    if (strlen(word) >= sizeof(s->candidates[0]) ||
        s->count >= (int)(sizeof(s->candidates)/sizeof(s->candidates[0]))) return;
    for (int i = 0; i < s->count; i++)
        if (!strcmp(s->candidates[i], word)) return;
    strcpy(s->candidates[s->count++], word);
}

static void lookup(ime_engine_t *s)
{
    s->count = 0;
    if (!*s->code) return;
    for (size_t i = 0; i < sizeof(phrases)/sizeof(*phrases); ++i)
        if (match(s->code, phrases[i].spelling, false) || match(s->code, phrases[i].spelling, true))
            add(s, phrases[i].word);
    ime_dictionary_lookup(s, add);
    for (size_t i = 0; i < sizeof(pinyin)/sizeof(*pinyin); i++)
        if (match(s->code, pinyin[i].syllable, false))
            for (const char *p = pinyin[i].chars; *p; p += 3)
                add(s, (char[]){p[0],p[1],p[2],0});
}

const char *ime_item(ime_engine_t *s, int i)
{
    if (i < 0) return "";
    if (*s->code) return i < s->count ? s->candidates[i] : "";
    return i < 10 ? (s->lang == CHINESE ? quick_cn : quick_en)[i] : "";
}

bool ime_begin(ime_engine_t *s, const ime_config_t *cfg)
{
    if (!cfg || !cfg->output || cfg->limit >= IME_CAP ||
        (cfg->initial && strlen(cfg->initial) >= IME_CAP)) return false;
    memset(s,0,sizeof(*s));
    s->config = *cfg;
    s->dirty = true;
    s->lang = cfg->english || cfg->password || cfg->mode != IME_EDIT ? ENGLISH : CHINESE;
    if (cfg->initial && cfg->mode == IME_EDIT) strcpy(s->text, cfg->initial);
    return true;
}

static void symbols(ime_engine_t *s)
{
    s->count = 0;
    for (const char *p = ascii; *p; p++) add(s, (char[]){*p,0});
    if (s->config.mode != IME_HID && !s->config.password)
        for (const char *p = punct; *p; p += 3) add(s, (char[]){p[0],p[1],p[2],0});
}

void ime_options(ime_engine_t *s)
{
    static const char *func[] = {"中文","选词","英文","符号","数字","空格","完成","退格","返回","取消"};
    static const char *ctrl[] = {"上","左","下","右","Ctrl+C","Ctrl+D","Esc","Tab","返回","退出"};
    memset(s->options, 0, sizeof(s->options));
    if (s->panel == BASE && s->config.mode == IME_EDIT && !*s->code)
        strcpy(s->options[IME_FINISH], "完成");
    for (int i = 0; i < IME_FINISH; i++) {
        char *v = s->options[i];
        switch (s->panel) {
        case BASE:
            if (s->lang == NUMBER) v[0] = "1234567890"[i];
            else if (i < 8) strcpy(v, groups[i]);
            else strcpy(v, i == 9 ? "退格" : s->lang == ENGLISH ? "大小写" : *s->code ? "首选" : "空格");
            break;
        case LETTER:
            if (i < 8 && !(i%2)) {
                int c = groups[s->group][i/2];
                v[0] = s->upper ? c : tolower(c);
            } else if (i >= 8) strcpy(v, i == 8 ? "大小写" : "返回");
            break;
        case FUNCTION:
            strcpy(v, func[i]);
            if (i == 0 && (s->config.mode == IME_HID || s->config.password)) strcpy(v,"空格");
            if (i == 1 && !*s->code) strcpy(v,s->config.mode == IME_HID ? "Tab" :
                                          s->config.mode == IME_TERMINAL ? "控制" : "返回");
            if (i == 6 && s->config.mode != IME_EDIT) strcpy(v,"Enter");
            if (i == 9 && s->config.mode != IME_EDIT) strcpy(v,"退出");
            break;
        case CONTROL: strcpy(v, ctrl[i]); break;
        case SYMBOL: case CANDIDATE:
            if (i < 8) {
                int idx = s->page*8+i;
                if (idx < s->count) strcpy(v, s->candidates[idx]);
            } else strcpy(v, i == 8 ? (s->page ? "上页" : "返回") :
                          (s->page*8+8 < s->count ? "下页" : "返回"));
            break;
        }
    }
}

static bool send(ime_engine_t *s, ime_event_t event, const char *text)
{
    if (s->config.output(s->config.ctx, event, text)) return true;
    s->notice = s->config.reject_hint ? s->config.reject_hint : "未发送，请重试";
    return false;
}

static void commit(ime_engine_t *s, const char *v)
{
    if (!*v) return;
    if (s->config.mode == IME_EDIT) {
        size_t n = strlen(s->text);
        if (n+strlen(v) > s->config.limit) { s->notice = "超出字节限制"; return; }
        strcpy(s->text+n, v);
    } else if (!send(s, IME_TEXT, v)) return;
    s->panel = BASE;
    s->code[0] = 0;
    s->count = 0;
}

static void erase(ime_engine_t *s)
{
    s->panel = BASE;
    if (*s->code) { s->code[strlen(s->code)-1] = 0; lookup(s); }
    else if (s->config.mode != IME_EDIT) send(s, IME_BACKSPACE, "");
    else {
        size_t n = strlen(s->text);
        if (n) {
            do { --n; } while (n && (s->text[n]&0xc0) == 0x80);
            s->text[n] = 0;
        }
    }
}

static void finish(ime_engine_t *s)
{
    if (strlen(s->text) > s->config.limit) s->notice = "超出字节限制";
    else s->closed = send(s, IME_DONE, s->text);
}

static void choose(ime_engine_t *s, int i)
{
    static const ime_event_t control[] = {IME_UP,IME_LEFT,IME_DOWN,IME_RIGHT,IME_CTRL_C,IME_CTRL_D,IME_ESCAPE,IME_TAB};
    if (i < 0 || i > IME_FINISH) return;
    ime_options(s);
    const char *v = s->options[i];
    if (!*v) return;
    s->notice = NULL;
    if (i == IME_FINISH) finish(s);
    else if (s->panel == SYMBOL || s->panel == CANDIDATE) {
        if (i < 8) commit(s, v);
        else if (i == 8 && s->page) s->page--;
        else if (i == 9 && s->page*8+8 < s->count) s->page++;
        else s->panel = BASE;
    } else if (s->panel == FUNCTION || s->panel == CONTROL) {
        bool ctrl = s->panel == CONTROL;
        s->panel = BASE;
        if (i == 9) s->closed = send(s, IME_CANCEL, "");
        else if (i == 8) return;
        else if (ctrl) send(s, control[i], "");
        else if (i == 7) erase(s);
        else if (*s->code) {
            if (i == 1 && s->count) { s->panel = CANDIDATE; s->page = 0; }
            else s->notice = "请先选词或退格";
        } else if (i == 0) {
            if (s->config.password || s->config.mode == IME_HID) commit(s, " ");
            else s->lang = CHINESE;
        } else if (i == 1) {
            if (s->config.mode == IME_TERMINAL) s->panel = CONTROL;
            if (s->config.mode == IME_HID) send(s, IME_TAB, "");
        } else if (i == 2) { s->lang = ENGLISH; s->upper = false; }
        else if (i == 3) { symbols(s); s->panel = SYMBOL; s->page = 0; }
        else if (i == 4) s->lang = NUMBER;
        else if (i == 5) commit(s, " ");
        else if (s->config.mode != IME_EDIT) send(s, IME_ENTER, "");
        else finish(s);
    } else if (s->panel == LETTER) {
        if (i == 9) s->panel = BASE;
        else if (i == 8) s->upper = !s->upper;
        else commit(s, v);
    } else if (s->lang == NUMBER) commit(s, v);
    else if (i == 9) erase(s);
    else if (s->lang == ENGLISH) {
        if (i == 8) s->upper = !s->upper;
        else { s->group = i; s->panel = LETTER; }
    } else if (i == 8) {
        if (!*s->code) commit(s, " ");
        else if (s->count) commit(s, s->candidates[0]);
        else s->notice = "无候选，请继续输入或退格";
    } else {
        size_t n = strlen(s->code);
        if (n+1 < sizeof(s->code)) { s->code[n] = '2'+i; s->code[n+1] = 0; lookup(s); }
        else s->notice = "拼音过长";
    }
}

static void shift(ime_engine_t *s, int delta)
{
    int last = *s->code ? s->count-1 : 9;
    int next = s->selected+delta;
    s->selected = next < 0 ? 0 : next > last ? last : next;
    s->dirty = true;
}

void ime_tick(ime_engine_t *s, uint32_t now)
{
    if (!s->down || s->blocked || s->fired) return;
    if (s->picking && s->edge && (int32_t)(now-s->repeat) >= 0) {
        shift(s, s->edge);
        s->repeat = now+210;
    }
    if (s->moved) return;
    uint32_t age = now-s->since;
    if (age >= IME_MENU_MS) {
        s->preview = false;
        s->fired = true;
        s->panel = s->panel == BASE ? FUNCTION : BASE;
        s->dirty = true;
    } else if (age >= IME_PREVIEW && !s->preview && s->panel == BASE && (!*s->code || s->count)) {
        s->preview = s->dirty = true;
    }
}

void ime_frame(ime_engine_t *s, bool down, int x, unsigned flags, uint32_t now)
{
    static const int up[] = {-1,8,5,7}, dn[] = {1,3,9,IME_FINISH};
    if ((flags & 6) || (down && !(flags & 1))) s->blocked = true;
    if (s->blocked) {
        s->blocked = down;
        s->down = s->preview = s->picking = false;
        s->dirty = true;
        return;
    }
    if (s->closed) return;
    if (!s->down) {
        if (!down) return;
        s->down = s->dirty = true;
        s->since = now;
        s->origin = s->anchor = s->pos = x;
        s->key = 2*(x/256);
        s->selected = s->edge = 0;
        s->fired = s->moved = s->preview = s->picking = false;
        s->notice = NULL;
        return;
    }
    ime_tick(s, now);
    if (!down) {
        if (s->picking) {
            if (!*s->code && s->selected == 9) { symbols(s); s->panel = SYMBOL; s->page = 0; }
            else commit(s, !*s->code && s->selected == 8 ? " " : ime_item(s, s->selected));
        } else if (!s->preview && !s->fired && now-s->since >= 30 &&
                   (s->moved || now-s->since < IME_PREVIEW)) choose(s, s->key);
        if (s->closed) ime_dictionary_close(s);
        s->down = s->preview = s->picking = false;
        s->dirty = true;
        return;
    }
    s->pos = x;
    if (s->fired) return;
    int d = x-s->origin, row = s->origin/256;
    if (s->preview) {
        if (!s->picking && abs(d) < 48) return;
        if (!s->picking) s->dirty = true;
        s->picking = s->moved = true;
        if (abs(x-s->anchor) >= 82) {
            shift(s, (x-s->anchor)/82);
            s->anchor = x;
        }
        int edge = x < 60 ? -1 : x > 963 ? 1 : 0;
        if (s->edge != edge) { s->edge = edge; s->repeat = now+300; }
    } else if (abs(d) >= 82) {
        int key = d < 0 ? up[row] : dn[row];
        if (s->key != key) s->dirty = true;
        s->moved = true;
        s->key = key;
    } else if (s->moved && s->key != -1 && abs(d) < 40) {
        s->key = -1;
        s->dirty = true;
    }
}
