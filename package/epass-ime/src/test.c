#include "engine.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>

static ime_engine_t s;
static uint32_t now;
static int events;
static ime_event_t last;
static char sent[IME_CAP];

static bool output(void *ctx, ime_event_t event, const char *text)
{
    (void)ctx;
    events++;
    last = event;
    strcpy(sent,text);
    return true;
}

static void press(int x) { ime_frame(&s,true,x,1,now); }
static void release(int ms) { now += ms; ime_frame(&s,false,0,0,now); }
static void key(int i)
{
    static const int pos[] = {128,128,384,384,640,640,896,896,384,640,896};
    static const int delta[] = {0,110,0,110,0,-110,0,-110,-110,110,110};
    press(pos[i]);
    now += 60;
    press(pos[i]+delta[i]);
    release(20);
}

static void menu(void) { press(128); release(1200); assert(s.panel==FUNCTION); }

int main(void)
{
    ime_config_t cfg = {.limit=12,.output=output};
    assert(ime_begin(&s,&cfg));
    key(4); key(5); key(1); key(7);
    assert(!strcmp(s.code,"6739"));
    key(IME_FINISH);
    assert(!s.closed && !events && !strcmp(s.code,"6739"));
    key(8);
    assert(!strcmp(s.text,"明日方舟"));
    key(8);
    assert(s.notice && strlen(s.text)==12);
    key(9);
    assert(!strcmp(s.text,"明日方"));
    menu(); key(6);
    assert(s.closed && last==IME_DONE && !strcmp(sent,"明日方"));
    cfg.mode=IME_TERMINAL;
    assert(ime_begin(&s,&cfg));
    key(IME_FINISH);
    assert(events==1 && !s.closed);
    key(0); key(0);
    assert(last==IME_TEXT && !strcmp(sent,"a"));
    menu(); key(1); key(4);
    assert(last==IME_CTRL_C);
    menu(); key(0);
    int before=events;
    key(5); key(2); key(2);
    assert(!strcmp(s.code,"744") && s.count>1 && events==before);
    press(380);
    ime_tick(&s,now+599);
    assert(!s.preview);
    now+=600; press(485);
    assert(s.preview && s.picking && s.selected==1);
    char word[32];
    strcpy(word,ime_item(&s,1));
    release(600);
    assert(events==before+1 && last==IME_TEXT && !strcmp(sent,word));
    press(384);
    ime_tick(&s,now+599);
    assert(!s.preview);
    ime_tick(&s,now+600);
    assert(s.preview && !s.picking);
    now+=640; press(490); release(30);
    assert(!strcmp(sent,"。"));
    key(9); assert(last==IME_BACKSPACE);
    menu(); key(6); assert(last==IME_ENTER);
    cfg.mode=IME_HID;
    assert(ime_begin(&s,&cfg));
    before=events;
    key(IME_FINISH);
    assert(events==before && !s.closed);
    menu(); key(1); assert(last==IME_TAB);
    key(8); key(5); key(0);
    assert(!s.tried_dictionary);
    assert(!strcmp(sent,"P"));
    before=events;
    press(123); ime_frame(&s,true,222,2,now+10); release(90);
    press(123); now+=100; press(223); press(123); release(20);
    assert(events==before && s.panel==BASE);
    menu(); key(9); assert(last==IME_CANCEL && s.closed);
    cfg.mode=IME_EDIT; cfg.password=true;
    assert(ime_begin(&s,&cfg));
    press(128); now+=340; press(238); release(30);
    assert(s.panel==LETTER && s.group==1);
    key(9);
    menu(); key(4); key(8); key(9);
    assert(!strcmp(s.text,"90"));
    menu(); key(7);
    assert(!strcmp(s.text,"9"));
    menu(); key(3);
    assert(s.panel==SYMBOL && s.count==32);
    key(9); key(0);
    assert(s.text[1]==':');
    key(IME_FINISH);
    assert(s.closed && last==IME_DONE && !strcmp(sent,"9:"));
    assert(ime_begin(&s,&cfg));
    key(0);
    key(IME_FINISH);
    assert(s.panel==LETTER && !s.closed);
    key(0);
    press(896); now+=60; press(1006); press(896); release(30);
    assert(!s.closed && !strcmp(s.text,"a"));
    key(IME_FINISH);
    assert(s.closed && last==IME_DONE && !strcmp(sent,"a"));
    assert(!s.dictionary);
    puts("ime ok");
}
