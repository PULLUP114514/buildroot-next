#pragma once
#include <stdint.h>

struct qc_surface {
    uint8_t *pixels;
    uint32_t pitch, uv_offset, size;
};
