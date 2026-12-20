#include "engine.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static ime_engine_t s;
static uint32_t now;

static bool output(void *ctx, ime_event_t event, const char *text)
{
    (void)ctx;
    (void)text;
    return event == IME_CANCEL;
}

static void key(int x, int delta, unsigned ms)
{
    ime_frame(&s, true, x, 1, now);
    now += ms;
    ime_frame(&s, true, x+delta, 1, now);
    ime_frame(&s, false, 0, 0, now+20);
    now += 50;
}

static void type(const char *digits)
{
    static const int pos[] = {128,128,384,384,640,640,896,896};
    static const int delta[] = {0,110,0,110,0,-110,0,-110};
    while (*s.code) key(640,110,60);
    for (; *digits; ++digits) {
        int i = *digits-'2';
        assert(i >= 0 && i < 8);
        key(pos[i],delta[i],60);
    }
}

static void check(const char *digits, const char *word)
{
    type(digits);
    for (int i=0; i<s.count; ++i)
        if (!strcmp(ime_item(&s,i),word)) return;
    fprintf(stderr,"missing %s: %s\n",digits,word);
    assert(0);
}

int main(int argc, char **argv)
{
    (void)argv;
    ime_config_t cfg = {.limit=96,.output=output};
    assert(ime_begin(&s,&cfg));
    assert(!s.tried_dictionary);
    check("768786","搜索");
    assert(s.dictionary);
    check("63648426744","能天使");
    check("687","能天使");
    check("3577","德克萨斯");
    check("6739","明日方舟");
    if (argc > 1) {
        char digits[24], word[32];
        int tested = 0;
        while (scanf("%23s %31s",digits,word)==2) {
            check(digits,word);
            tested++;
        }
        printf("%d entries verified\n",tested);
    }
    key(128,0,1200);
    key(640,110,60);
    assert(s.closed && !s.dictionary);
    puts("dictionary ok");
}
