#pragma once
#include "epass_ime.h"

enum { IME_CAP = 512, IME_PREVIEW = 600, IME_MENU_MS = 2 * IME_PREVIEW };
enum ime_panel { BASE, LETTER, FUNCTION, CONTROL, SYMBOL, CANDIDATE };
enum ime_language { CHINESE, ENGLISH, NUMBER };
enum { IME_FINISH = 10 };
typedef struct {
    ime_config_t config;
    char text[IME_CAP], code[24], options[IME_FINISH+1][40], candidates[320][32];
    int count, page, group, selected, key, origin, pos, anchor, edge;
    enum ime_panel panel;
    enum ime_language lang;
    bool upper, down, blocked, moved, preview, picking, fired, closed, dirty;
    uint32_t since, repeat;
    const char *notice;
    const uint8_t *dictionary;
    size_t dictionary_size;
    bool tried_dictionary;
} ime_engine_t;

void ime_dictionary_lookup(ime_engine_t *s, void (*add)(ime_engine_t *, const char *));
void ime_dictionary_close(ime_engine_t *s);
bool ime_begin(ime_engine_t *s, const ime_config_t *config);
void ime_frame(ime_engine_t *s, bool down, int x, unsigned flags, uint32_t now);
void ime_tick(ime_engine_t *s, uint32_t now);
const char *ime_item(ime_engine_t *s, int index);
void ime_options(ime_engine_t *s);
