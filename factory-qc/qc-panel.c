#define _DEFAULT_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <linux/input.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <drm_fourcc.h>
#include <tinyalsa/asoundlib.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include "qc-surface.h"

int qc_video(struct qc_surface *, char *, size_t);
enum page { VIDEO, INPUTS, DISPLAY, AUDIO, SUMMARY, EXIT_CONFIRM, EXITING };
static const char *const pages[] = {"video", "inputs", "display", "audio", "summary", "exit-confirm", "exit"};
static const char *const titles[] = {"视频解码", "输入检查", "屏幕与背光", "耳机听测", "自检结果", "退出自检？", "自检已结束"};
static struct item { const char *id, *name; char status[14], detail[400]; } items[] = {
    {"video","H.265 硬件解码","",""}, {"motion","视频目视","",""}, {"slide","触控条行程","",""},
    {"press","电源键","",""}, {"visual","色条与背光","",""}, {"stereo","耳机左右声道","",""},
    {"nand","SPI NAND","",""}, {"temp","片内温度","",""}, {"bmc","管理控制器","",""},
    {"battery","电池采样","",""}, {"sd","存储卡","",""},
    {"touch","触控通信","",""}, {"keys","按键设备","",""}, {"audio","音频接口","",""},
    {"installed","固件回读","",""}, {"ble","BLE 扫描","",""}, {"xtal_ppm","C3 相对 D1s 频偏","",""},
    {"screen","显示输出","",""},
    {"bmc_uart","管理芯片 RAM / UART","",""}, {"charger","充电芯片","",""}, {"touch_ram","触控芯片 RAM","",""}
};
#define COUNT ((int)(sizeof(items)/sizeof(items[0])))
static struct qc_surface scanout, shadow;
static int touch_fd=-1, key_fd=-1, x_pos, contact, low, high, cancelled, power_down;
static int selection=1, summary_page, auto_done, brightness_step;
enum { AUDIO_RATE = 16000, AUDIO_PERIOD = 1024, TONE_FRAMES = AUDIO_RATE / 40 };
enum audio_state { AUDIO_WAITING, AUDIO_LEFT, AUDIO_RIGHT, AUDIO_FAILED };
static struct pcm *audio_pcm;
static enum audio_state audio_state;
static uint64_t audio_written;
static int16_t audio_tones[2][TONE_FRAMES][2];
static int resume_audio;
static long entered, touched_at, last_power;
static enum page page, return_page;
static int exit_error;
static FT_Library ft;
static FT_Face face;
static char sid[48], backlight[256];
static const unsigned bg=0x102027, panel=0x1b3037, ink=0xeaf4f1, muted=0xa4c0c1,
                      green=0x7ce4ae, gold=0xffcd78, red=0xff9492, track=0x476065;

static long ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec*1000L + t.tv_nsec/1000000;
}
static int item(const char *id) {
    for (int i=0;i<COUNT;i++) if (!strcmp(items[i].id,id)) return i;
    return -1;
}
static int listed(int i) {
    return *items[i].status || (i < item("bmc_uart") && strcmp(items[i].id,"installed"));
}
static int summary_pages(void) {
    int count=0;
    for (int i=0;i<COUNT;i++) if (listed(i)) count++;
    return (count+8)/9;
}
static void result(const char *id, const char *status, const char *detail) {
    int i=item(id);
    snprintf(items[i].status,sizeof(items[i].status),"%s",status);
    snprintf(items[i].detail,sizeof(items[i].detail),"%s",detail);
    FILE *f=fopen("/tmp/qc-manual.new","w");
    if (!f) return;
    for (int j=0;j<COUNT;j++)
        if ((j<6 || !strcmp(items[j].id,"screen")) && *items[j].status)
            fprintf(f,"%s\t%s\t%s\n",items[j].id,items[j].status,items[j].detail);
    fclose(f);
    rename("/tmp/qc-manual.new","/tmp/qc-manual.tsv");
}
static void load_auto(void) {
    FILE *f=fopen("/tmp/qc-auto.tsv","r");
    if (!f) return;
    char line[640];
    while (fgets(line,sizeof(line),f)) {
        line[strcspn(line,"\r\n")]=0;
        char *s=strchr(line,'\t');
        if (!s) continue;
        *s++=0;
        char *d=strchr(s,'\t');
        if (!d) continue;
        *d++=0;
        int i=item(line);
        if (i<0 || strlen(s)>=sizeof(items[i].status)) continue;
        strcpy(items[i].status,s);
        snprintf(items[i].detail,sizeof(items[i].detail),"%.*s",(int)sizeof(items[i].detail)-1,d);
    }
    fclose(f);
    auto_done=access("/tmp/qc-auto.done",F_OK)==0;
}
static const char *label(const char *status) {
    if (!strcmp(status,"PASS")) return "通过";
    if (!strcmp(status,"MEASURED")) return "已测";
    if (!strcmp(status,"FAIL")) return "异常";
    if (!strcmp(status,"SKIP")) return "跳过";
    return "待测";
}
static unsigned tint(const char *status) {
    if (!strcmp(status,"MEASURED")) return ink;
    return !strcmp(status,"PASS")?green:!strcmp(status,"FAIL")?red:gold;
}
static void radio_reading(const struct item *row,char *value,size_t size) {
    if (!strcmp(row->id,"xtal_ppm") && !strcmp(row->status,"MEASURED")) {
        const char *p=strstr(row->detail,"relative_ppm=");
        if (!p) return;
        p+=strlen("relative_ppm=");
        char *end;
        double ppm=strtod(p,&end);
        if (end!=p && (*end==' ' || !*end) && isfinite(ppm))
            snprintf(value,size,"%+.2f ppm",ppm);
    } else if (!strcmp(row->id,"ble")) {
        const char *p=strstr(row->detail,"addresses=");
        if (!p) return;
        p+=strlen("addresses=");
        const char *limit="";
        if (!strncmp(p,"≥",strlen("≥"))) { limit="≥"; p+=strlen("≥"); }
        int count,rssi;
        int fields=sscanf(p,"%d best_dBm=%d",&count,&rssi);
        if (fields==2) snprintf(value,size,"%s%d 个  %d dBm",limit,count,rssi);
        else if (fields==1) snprintf(value,size,"%s%d 个地址",limit,count);
    }
}
struct color { uint8_t y,u,v; };
static struct color yuv(unsigned rgb) {
    int r=(rgb>>16)&255,g=(rgb>>8)&255,b=rgb&255;
    return (struct color){16+((66*r+129*g+25*b+128)>>8),
                          128+((-38*r-74*g+112*b+128)>>8),
                          128+((112*r-94*g-18*b+128)>>8)};
}
static void box(int x,int y,int w,int h,unsigned color) {
    struct color c=yuv(color);
    for (int j=y;j<y+h;j++) memset(shadow.pixels+j*shadow.pitch+x,c.y,w);
    uint16_t uv=c.u|(c.v<<8);
    for (int j=y/2;j<(y+h+1)/2;j++) {
        uint16_t *row=(uint16_t *)(shadow.pixels+shadow.uv_offset+j*shadow.pitch);
        for (int i=x/2;i<(x+w+1)/2;i++) row[i]=uv;
    }
}
static void text_at(int x,int y,int size,unsigned color,const char *str) {
    FT_Set_Pixel_Sizes(face,0,size);
    struct color fg=yuv(color);
    while (*str) {
        wchar_t wc;
        int n=mbtowc(&wc,str,4);
        if (n<=0) break;
        str+=n;
        if (FT_Load_Char(face,wc,FT_LOAD_RENDER)) continue;
        FT_GlyphSlot g=face->glyph;
        for (unsigned r=0;r<g->bitmap.rows;r++) {
            int py=y-g->bitmap_top+(int)r;
            if (py<0 || py>=1280) continue;
            uint8_t *row=shadow.pixels+py*shadow.pitch;
            for (unsigned c=0;c<g->bitmap.width;c++) {
                int px=x+g->bitmap_left+(int)c;
                if (px<0 || px>=720) continue;
                int a=g->bitmap.buffer[r*g->bitmap.pitch+c];
                if (!a) continue;
                row[px]=(fg.y*a+row[px]*(255-a))/255;
                if (!(px&1) && !(py&1)) {
                    uint8_t *uv=shadow.pixels+shadow.uv_offset+(py/2)*shadow.pitch+px;
                    uv[0]=(fg.u*a+uv[0]*(255-a))/255;
                    uv[1]=(fg.v*a+uv[1]*(255-a))/255;
                }
            }
        }
        x+=(int)(g->advance.x>>6);
        if (x>=716) break;
    }
}
static void bright(int value) {
    FILE *f=fopen(backlight,"w");
    if (f) { fprintf(f,"%d\n",value); fclose(f); }
}
static void start_audio(void);
static void stop_audio(void) {
    if (audio_pcm) pcm_close(audio_pcm);
    audio_pcm = NULL;
    audio_state = AUDIO_WAITING;
}
static void set_page(enum page to) {
    if (page==AUDIO && to!=AUDIO) stop_audio();
    page=to; entered=ms(); selection=1; brightness_step=0;
    FILE *f=fopen("/tmp/qc-page.new","w");
    if (f) { fprintf(f,"PAGE %s\n",pages[to]); fclose(f); rename("/tmp/qc-page.new","/tmp/qc-page"); }
    bright(7);
    if (to==AUDIO) start_audio();
}
static int strip_y(int raw) {
    if (raw<=0) return 0;
    if (raw>=1023) return 640;
    return (raw*640+511)/1023;
}
static int strip_zone(int raw) {
    return raw<342 ? 0 : raw<683 ? 1 : 2;
}
static void strip(const char *const words[3],const unsigned colors[3]) {
    static const char *const zones[]={"上","中","下"};
    const int bounds[]={0,strip_y(342),strip_y(683),641};
    int active=page==INPUTS?strip_zone(x_pos):selection;
    for (int i=0;i<3;i++) {
        int y=bounds[i], h=bounds[i+1]-y, middle=y+h/2;
        box(606,y+1,114,h-2,panel);
        box(708,y+1,10,h-2,i==active?colors[i]:track);
        if (words) {
            text_at(620,middle-9,23,muted,zones[i]);
            text_at(614,middle+33,27,colors[i],words[i]);
        } else {
            text_at(628,middle+10,30,i==active?green:muted,zones[i]);
        }
    }
    if (contact || page==INPUTS) {
        int y=strip_y(x_pos);
        box(696,y<5?0:y-5,24,10,contact?ink:muted);
    }
}
static void options(void) {
    strip((const char *[]){"异常","跳过","通过"},(unsigned[]){red,gold,green});
    text_at(40,1070,29,ink,"轻点右侧滑条对应段选择");
    text_at(40,1120,25,muted,"滑动可预选，短按电源键确认");
}
static void draw(void) {
    box(0,0,720,1280,bg);
    text_at(40,75,30,green,"ePass Next   /   出厂自检");
    char s[160];
    snprintf(s,sizeof(s),"srgncity   ·   %s",strlen(sid)>=8?sid+strlen(sid)-8:sid);
    text_at(40,130,24,muted,s);
    if (page<=SUMMARY) {
        box(40,174,520,3,track);
        box(40,174,104*(page+1),3,green);
    }
    text_at(40,286,62,ink,titles[page]);
    if (page==VIDEO) {
        text_at(40,371,35,ink,"480 × 480     H.265 / HEVC");
        text_at(40,435,29,muted,"60 帧动态测试图，24 帧／秒");
        int v=item("video");
        text_at(40,618,42,tint(items[v].status),*items[v].status?label(items[v].status):"即将播放");
        if (*items[v].status) {
            unsigned decoded=0,shown=0;
            sscanf(items[v].detail,"HEVC 480x480 24fps decoded=%u displayed=%u",&decoded,&shown);
            snprintf(s,sizeof(s),"解码 %u / 60     显示 %u / 60",decoded,shown);
            text_at(40,692,34,ink,s);
        }
        text_at(40,813,30,ink,"画面运动是否连贯、颜色是否正常？");
        text_at(40,875,25,muted,"沿右侧滑条从上滑到下可重播");
        const struct item *ble=&items[item("ble")], *clock=&items[item("xtal_ppm")];
        char peers[48]="", offset[48]="";
        radio_reading(ble,peers,sizeof(peers));
        radio_reading(clock,offset,sizeof(offset));
        text_at(40,948,27,muted,"BLE 扫描");
        text_at(295,948,29,tint(ble->status),*peers?peers:label(ble->status));
        text_at(40,998,27,muted,"C3 相对 D1s 频偏");
        text_at(295,998,29,tint(clock->status),*offset?offset:label(clock->status));
        if (*offset) text_at(501,996,21,muted,"正值表示 C3 更快");
        options();
    } else if (page==INPUTS) {
        text_at(40,372,32,ink,"沿右侧滑条从上滑到下，再松手。");
        text_at(40,427,32,ink,"短按并松开电源键，顺序不限。");
        strip(NULL,(unsigned[]){green,green,green});
        snprintf(s,sizeof(s),"输入 X   %d / 1023",x_pos); text_at(40,557,34,ink,s);
        snprintf(s,sizeof(s),"屏上 Y   %d / 640",strip_y(x_pos)); text_at(40,622,29,muted,s);
        text_at(40,765,34,muted,"触控条"); text_at(415,765,38,tint(items[2].status),label(items[2].status));
        text_at(40,855,34,muted,"电源键"); text_at(415,855,38,tint(items[3].status),label(items[3].status));
        text_at(40,1080,28,ink,"两项通过后自动进入屏幕检查");
        text_at(40,1150,25,muted,"连续短按两次电源键可跳过待测项");
        text_at(40,1192,24,muted,"也可按住滑条中段两秒再松手");
    } else if (page==DISPLAY) {
        static const unsigned bars[]={0xffffff,0xffff00,0x00ffff,0x00ff00,0xff00ff,0xff0000,0x0000ff,0};
        for (int i=0;i<8;i++) {
            box(i*90,680,90,228,bars[i]);
            box(i*90,920,90,56,0x010101*(i*255/7));
        }
        text_at(40,390,30,ink,"观察色条、灰阶和背光明暗变化");
        options();
    } else if (page==AUDIO) {
        text_at(40,398,36,ink,"低音在左，高音在右，交替播放");
        text_at(40,485,29,muted,"已自动播放，接上耳机确认左右声道");
        if (audio_state==AUDIO_LEFT || audio_state==AUDIO_RIGHT)
            text_at(40,680,112,green,audio_state==AUDIO_LEFT?"左":"右");
        else
            text_at(40,630,36,audio_state==AUDIO_FAILED?red:gold,
                    audio_state==AUDIO_FAILED?"播放失败":"正在启动播放");
        text_at(40,817,30,ink,"没接耳机，轻点滑条中段跳过");
        options();
    } else if (page==SUMMARY) {
        int total=0,passed=0,fail=0,pending=0;
        for (int i=0;i<COUNT;i++) {
            if (!listed(i)) continue;
            fail+=!strcmp(items[i].status,"FAIL");
            if (!strcmp(items[i].id,"xtal_ppm")) {
                pending+=strcmp(items[i].status,"MEASURED")!=0;
            } else {
                total++; passed+=!strcmp(items[i].status,"PASS");
                pending+=strcmp(items[i].status,"PASS")!=0;
            }
        }
        snprintf(s,sizeof(s),"%s    %d / %d 项通过",fail?"有异常":pending?"未全部验收":"全部通过",passed,total);
        text_at(40,374,36,fail?red:pending?gold:green,s);
        int row=0;
        for (int i=0;i<COUNT;i++) {
            if (!listed(i)) continue;
            int r=row++-summary_page*9;
            if (r<0 || r>=9) continue;
            int y=442+r*66;
            box(40,y-38,544,56,panel);
            text_at(52,y,26,ink,items[i].name);
            const char *detail=items[i].detail;
            int value, pct;
            char number[48]="";
            if (!strcmp(items[i].id,"temp") && sscanf(detail,"%d",&value)==1)
                snprintf(number,sizeof(number),"%.1f °C",value/1000.0);
            if (!strcmp(items[i].id,"battery")) {
                const char *line=strstr(detail,"SPI ");
                int got=sscanf(line?line+4:detail,"%d µV, %d",&value,&pct);
                if (got==2)
                    snprintf(number,sizeof(number),"%.3f V   %d%%",value/1000000.0,pct);
                else if (got==1 && value>0)
                    snprintf(number,sizeof(number),"%.3f V",value/1000000.0);
            }
            if (!strcmp(items[i].id,"ble") || !strcmp(items[i].id,"xtal_ppm"))
                radio_reading(&items[i],number,sizeof(number));
            if (!strcmp(items[i].id,"xtal_ppm"))
                text_at(40,1030,24,muted,"频偏仅记录，正值表示 C3 更快");
            text_at(280,y,22,muted,number);
            text_at(503,y,26,tint(items[i].status),
                    !*items[i].status && !strcmp(items[i].id,"installed")?"未选":label(items[i].status));
        }
        snprintf(s,sizeof(s),"第 %d / %d 页",summary_page+1,summary_pages());
        text_at(40,1100,28,muted,s);
        strip((const char *[]){"上一页","下一页","退出"},(unsigned[]){ink,ink,gold});
        text_at(40,1164,26,ink,"上下滑过整条可重测；短按电源键翻页");
        text_at(40,1216,25,muted,"退出可轻点滑条下段或连按两次电源键");
    } else if (page==EXIT_CONFIRM) {
        strip((const char *[]){"取消","取消","退出"},(unsigned[]){ink,ink,gold});
        text_at(40,401,32,ink,"按住右侧滑条下段两秒后松手");
        text_at(40,469,28,muted,"轻点上段或中段返回");
        if (contact && selection==2) {
            long held=ms()-touched_at;
            box(40,580,496,12,track);
            box(40,580,(int)(held>=2000?496:held*496/2000),12,gold);
            text_at(40,655,28,ink,held>=2000?"松手退出":"请继续按住");
        }
        text_at(40,804,28,ink,"也可连续短按两次电源键确认");
        text_at(40,869,25,muted,"等待十二秒将返回原页面");
        if (exit_error) text_at(40,955,28,red,"退出请求未送达，请重试");
    } else {
        text_at(40,405,32,ink,"正在重启进入 FEL 模式");
        text_at(40,500,28,muted,"工位电脑已保存本轮记录");
    }
    if (page<SUMMARY) text_at(40,1244,23,muted,"按住右侧上段两秒再松手可退出自检");
    memcpy(scanout.pixels,shadow.pixels,shadow.size);
}
static void play_video(void) {
    char detail[180];
    int rc=qc_video(&scanout,detail,sizeof(detail));
    result("video",rc?"FAIL":"PASS",detail);
    entered=ms();
}
static void audio_error(const char *detail) {
    fprintf(stderr, "耳机听测：%s\n", detail);
    stop_audio();
    audio_state = AUDIO_FAILED;
}
static void start_audio(void) {
    if (audio_pcm) return;
    const struct pcm_config config = {
        .channels = 2, .rate = AUDIO_RATE, .format = PCM_FORMAT_S16_LE,
        .period_size = AUDIO_PERIOD, .period_count = 2, .start_threshold = AUDIO_PERIOD,
    };
    audio_pcm = pcm_open(0, 0, PCM_OUT | PCM_NONBLOCK | PCM_NORESTART, &config);
    if (!audio_pcm || !pcm_is_ready(audio_pcm)) {
        audio_error(audio_pcm ? pcm_get_error(audio_pcm) : "打开 PCM 失败");
        return;
    }
    for (unsigned i = 0; i < TONE_FRAMES; i++) {
        double phase = 2 * acos(-1.0) * 440 * i / AUDIO_RATE;
        audio_tones[0][i][0] = (int16_t)lround(2100 * sin(phase));
        audio_tones[1][i][1] = (int16_t)lround(2100 * sin(2 * phase));
    }
    audio_written = 0;
    audio_state = AUDIO_WAITING;
}
static int update_audio(void) {
    if (!audio_pcm) return 0;
    unsigned budget = pcm_get_buffer_size(audio_pcm);
    while (budget) {
        unsigned channel = audio_written / AUDIO_RATE % 2;
        unsigned offset = audio_written % TONE_FRAMES;
        unsigned frames = TONE_FRAMES - offset;
        if (frames > budget) frames = budget;
        int written = pcm_writei(audio_pcm, audio_tones[channel][offset], frames);
        if (written < 0) {
            if (errno == EAGAIN || errno == EINTR) break;
            if (errno == EPIPE && pcm_prepare(audio_pcm) == 0) {
                audio_written = 0;
                audio_state = AUDIO_WAITING;
                return 1;
            }
            audio_error(pcm_get_error(audio_pcm));
            return 1;
        }
        if (!written) break;
        audio_written += written;
        budget -= written;
    }
    if (audio_written < AUDIO_PERIOD) return 0;
    errno = 0;
    long delay = pcm_get_delay(audio_pcm);
    if (delay < 0 && errno) {
        if (errno == EINTR || errno == EPIPE) return 0;
        audio_error(strerror(errno));
        return 1;
    }
    // The PCM queue can already contain the next channel while the current one is audible.
    uint64_t played = audio_written;
    if (delay > 0) played = (uint64_t)delay < played ? played - (uint64_t)delay : 0;
    enum audio_state next = (played / AUDIO_RATE % 2) ? AUDIO_RIGHT : AUDIO_LEFT;
    int changed = audio_state != next;
    audio_state = next;
    return changed;
}
static void skip_inputs(void) {
    if (!*items[2].status) result("slide","SKIP","未捕获完整滑动");
    if (!*items[3].status) result("press","SKIP","未捕获短按释放");
    set_page(DISPLAY);
}
static void choose(int zone) {
    const char *status=zone==0?"FAIL":zone==2?"PASS":"SKIP";
    if (page==VIDEO) {
        result("motion",status,"板端目视选择"); set_page(INPUTS);
    } else if (page==DISPLAY && brightness_step==2) {
        result("visual",status,"板端色条与背光选择"); set_page(AUDIO);
    } else if (page==AUDIO) {
        result("stereo",zone==2 && audio_state==AUDIO_FAILED?"FAIL":status,"板端听测选择");
        set_page(SUMMARY);
    }
}
static void ask_exit(void) {
    return_page=page;
    resume_audio=audio_pcm!=NULL;
    exit_error=0;
    last_power=0;
    set_page(EXIT_CONFIRM);
}
static void cancel_exit(void) {
    set_page(return_page);
    if (resume_audio) start_audio();
}
static void request_exit(void) {
    FILE *f=fopen("/tmp/qc-exit-request.panel","w");
    if (f) {
        int wrote=fputs("panel\n",f);
        int closed=fclose(f);
        if (wrote>=0 && !closed && !rename("/tmp/qc-exit-request.panel","/tmp/qc-exit-request"))
            return;
    }
    exit_error=1;
}
static void finish_exit(void) {
    if ((page==SUMMARY || (page==EXIT_CONFIRM && return_page==SUMMARY)) &&
        access("/tmp/qc-auto.done",F_OK)==0) {
        int fd=open("/tmp/qc-summary.done",O_WRONLY|O_CREAT|O_CLOEXEC,0600);
        if (fd>=0) close(fd);
    }
    set_page(EXITING);
    draw();
    for (;;) pause();
}
static int open_event(const char *name) {
    glob_t paths={0};
    int fd=-1;
    glob("/sys/class/input/event*/device/name",0,NULL,&paths);
    for (size_t i=0;i<paths.gl_pathc;i++) {
        char value[80]={0}; FILE *f=fopen(paths.gl_pathv[i],"r");
        if (!f) continue;
        if (fgets(value,sizeof(value),f)) value[strcspn(value,"\n")]=0;
        fclose(f);
        int number;
        if (strcmp(value,name) || sscanf(paths.gl_pathv[i],"/sys/class/input/event%d/",&number)!=1) continue;
        snprintf(value,sizeof(value),"/dev/input/event%d",number);
        fd=open(value,O_RDONLY|O_NONBLOCK|O_CLOEXEC); break;
    }
    globfree(&paths); return fd;
}
static void touch_event(struct input_event e) {
    if (e.type==EV_SYN && e.code==SYN_DROPPED) { contact=0; return; }
    if (e.type==EV_ABS && e.code==ABS_MISC) cancelled=e.value&4;
    if (e.type==EV_ABS && e.code==ABS_X) {
        x_pos=e.value<0?0:e.value>1023?1023:e.value;
        if (contact) {
            if (x_pos<low) low=x_pos;
            if (x_pos>high) high=x_pos;
            selection=strip_zone(x_pos);
        }
    }
    if (e.type!=EV_KEY || e.code!=BTN_TOUCH) return;
    if (e.value==1) {
        contact=1; low=1024; high=-1; touched_at=ms(); selection=strip_zone(x_pos);
    } else if (e.value==0 && contact) {
        contact=0;
        if (cancelled) return;
        int span=high>=low?high-low:0;
        selection=strip_zone(x_pos);
        long duration=ms()-touched_at;
        int stationary=span<120 && (high<low || strip_zone(low)==strip_zone(high));
        if (page==EXIT_CONFIRM) {
            if (selection==2 && stationary && duration>=2000) request_exit();
            else if (selection!=2 && stationary && duration<900) cancel_exit();
            return;
        }
        if (selection==0 && stationary && duration>=2000) {
            ask_exit();
            return;
        }
        if (span>=512) {
            char detail[96];
            snprintf(detail,sizeof(detail),"press+release X min=%d max=%d span=%d",low,high,span);
            result("slide","PASS",detail);
            if (page==VIDEO) play_video();
            else if (page==AUDIO) start_audio();
            else if (page==SUMMARY) {
                for (int i=0;i<6;i++) { items[i].status[0]=0; items[i].detail[0]=0; }
                set_page(VIDEO); play_video();
            }
        } else if (page==INPUTS && selection==1 && stationary && duration>=2000) {
            skip_inputs();
        } else if (span<120 && duration<900) {
            if (page==SUMMARY) {
                int n=summary_pages();
                if (selection==2) ask_exit();
                else summary_page=(summary_page+(selection==0?n-1:1))%n;
            }
            else if (page!=INPUTS && ms()-entered>450) choose(selection);
        }
    }
}
static void power_event(struct input_event e) {
    if (e.type==EV_SYN && e.code==SYN_DROPPED) { power_down=0; return; }
    if (e.type!=EV_KEY || e.code!=KEY_0) return;
    if (e.value==1) power_down=1;
    else if (e.value==0 && power_down) {
        power_down=0;
        if (page==EXIT_CONFIRM) {
            if (ms()-entered<=450) return;
            if (last_power && ms()-last_power<650) request_exit();
            last_power=ms();
            return;
        }
        result("press","PASS","KEY_0 down+up");
        if (page==SUMMARY) {
            if (last_power && ms()-last_power<650) { ask_exit(); return; }
            summary_page=(summary_page+1)%summary_pages();
        }
        else if (page==INPUTS) {
            if (ms()-last_power<650) skip_inputs();
        } else if (ms()-entered>450) choose(selection);
        last_power=ms();
    }
}
static int open_screen(void) {
    int fd=-1;
    for (int i=0;i<40 && fd<0;i++) {
        fd=open("/dev/dri/card0",O_RDWR|O_CLOEXEC);
        if (fd<0) usleep(150000);
    }
    if (fd<0 || drmSetMaster(fd)<0) return -1;
    drmModeRes *res=drmModeGetResources(fd);
    if (!res || !res->count_crtcs || !res->count_connectors) return -1;
    uint32_t crtc=res->crtcs[0], conn_id=res->connectors[0];
    drmModeConnector *conn=drmModeGetConnector(fd,conn_id);
    if (!conn || !conn->count_modes || conn->modes[0].hdisplay!=720 ||
        conn->modes[0].vdisplay!=1280) return -1;
    struct drm_mode_create_dumb bo={.width=720,.height=1280+640,.bpp=8};
    if (drmIoctl(fd,DRM_IOCTL_MODE_CREATE_DUMB,&bo)<0) return -1;
    uint32_t handles[4]={bo.handle,bo.handle}, pitches[4]={bo.pitch,bo.pitch};
    uint32_t offsets[4]={0,bo.pitch*1280}, fb;
    if (drmModeAddFB2(fd,720,1280,DRM_FORMAT_NV12,handles,pitches,offsets,&fb,0)<0) return -1;
    struct drm_mode_map_dumb map={.handle=bo.handle};
    if (drmIoctl(fd,DRM_IOCTL_MODE_MAP_DUMB,&map)<0) return -1;
    scanout=(struct qc_surface){.pixels=mmap(NULL,bo.size,PROT_READ|PROT_WRITE,MAP_SHARED,fd,map.offset),
        .pitch=bo.pitch,.uv_offset=offsets[1],.size=bo.pitch*1920};
    if (scanout.pixels==MAP_FAILED) return -1;
    shadow=scanout;
    shadow.pixels=calloc(1,shadow.size);
    if (!shadow.pixels || drmModeSetCrtc(fd,crtc,fb,0,0,&conn_id,1,&conn->modes[0])<0) return -1;
    drmModeFreeConnector(conn); drmModeFreeResources(res);
    return 0;
}
int main(void) {
    setlocale(LC_CTYPE,"C.UTF-8");
    FILE *f=fopen("/proc/cmdline","r");
    char cmd[2048];
    if (f && fgets(cmd,sizeof(cmd),f)) {
        char *p=strstr(cmd,"epass_qc_sid=");
        if (p) sscanf(p+13,"%32[0-9a-f]",sid);
    }
    if (f) fclose(f);
    glob_t bl={0};
    if (!glob("/sys/class/backlight/*/brightness",0,NULL,&bl) && bl.gl_pathc)
        snprintf(backlight,sizeof(backlight),"%s",bl.gl_pathv[0]);
    globfree(&bl);
    if (FT_Init_FreeType(&ft) || FT_New_Face(ft,"/qc-font.otf",0,&face)) return 1;
    if (open_screen()<0) {perror("DRM NV12 modeset"); return 1;}
    touch_fd=open_event("CH32 touch slider"); key_fd=open_event("keys");
    struct input_absinfo axis;
    if (touch_fd>=0 && ioctl(touch_fd,EVIOCGABS(ABS_X),&axis)==0) x_pos=axis.value;
    set_page(VIDEO); draw(); result("screen","PASS","DRM 720x1280");
    usleep(700000); play_video(); draw();
    long refreshed=0;
    for (;;) {
        if (access("/tmp/qc-exit-request",F_OK)==0) finish_exit();
        struct pollfd nodes[]={{touch_fd,POLLIN,0},{key_fd,POLLIN,0}};
        int changed=0;
        poll(nodes,2,audio_pcm?20:100);
        for (int i=0;i<2;i++) if (nodes[i].revents&POLLIN) {
            struct input_event e;
            while (read(nodes[i].fd,&e,sizeof(e))==sizeof(e)) {
                if (i==0) touch_event(e); else power_event(e);
                changed=1;
            }
        }
        if (page==EXIT_CONFIRM && ms()-entered>=12000 && !contact) {
            cancel_exit(); changed=1;
        }
        if (page==EXIT_CONFIRM && contact && selection==2 && ms()-touched_at<2200) changed=1;
        if (page==INPUTS && ms()-entered>1200 && *items[2].status && *items[3].status) {
            set_page(DISPLAY); changed=1;
        }
        if (page==DISPLAY && brightness_step<2 && ms()-entered>(brightness_step?2000:700)) {
            bright(brightness_step?7:2); brightness_step++; changed=1;
        }
        if (touch_fd<0 && key_fd<0 && ms()-entered>120000 && page!=SUMMARY) {
            if (page==INPUTS) skip_inputs();
            else if (page==AUDIO || page==DISPLAY || page==VIDEO) choose(1);
            changed=1;
        }
        if (!auto_done && ms()-refreshed>500) {
            load_auto(); refreshed=ms(); changed=1;
        }
        changed |= update_audio();
        if (changed) draw();
    }
}
