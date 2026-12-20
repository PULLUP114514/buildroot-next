#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef enum { IME_EDIT, IME_TERMINAL, IME_HID } ime_mode_t;
typedef enum {
    IME_TEXT, IME_DONE, IME_CANCEL, IME_ENTER, IME_TAB, IME_BACKSPACE,
    IME_UP, IME_DOWN, IME_LEFT, IME_RIGHT, IME_ESCAPE, IME_CTRL_C, IME_CTRL_D
} ime_event_t;
typedef bool (*ime_output_t)(void *ctx, ime_event_t event, const char *utf8);
typedef enum { IME_SYSTEM, IME_SABLE, IME_LONE } ime_theme_t;
typedef struct {
    ime_mode_t mode;
    ime_theme_t theme;
    const char *title, *initial;
    const char *reject_hint;
    size_t limit;
    bool english, password;
    ime_output_t output;
    void *ctx;
} ime_config_t;

bool epass_ime_open(const ime_config_t *config);
typedef void (*ime_frame_fn)(bool, int, unsigned, uint32_t);
typedef void (*ime_tick_fn)(uint32_t);
bool epass_ime_bind(ime_frame_fn *frame, ime_tick_fn *tick, const ime_config_t *config);
bool epass_ime_active(void);
void epass_ime_close(void);
void epass_ime_frame(bool down, int x, unsigned flags, uint32_t ms);
void epass_ime_tick(uint32_t ms);
void epass_ime_interrupt(void);
bool epass_ime_dirty(void);
