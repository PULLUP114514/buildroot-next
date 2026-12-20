#pragma once
#include "epass_ime.h"
#include "hal_input.h"

static inline bool epass_ime_attach(hal_input_t *input, const ime_config_t *config)
{
    return input && epass_ime_bind(&input->capture, &input->capture_tick, config);
}
