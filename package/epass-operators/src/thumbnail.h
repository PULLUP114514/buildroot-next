#ifndef EPASS_THUMBNAIL_H
#define EPASS_THUMBNAIL_H
#include <stddef.h>
#include <stdio.h>

int operator_thumbnail(const unsigned char *data, size_t length, FILE *out);
int image_thumbnail_stream(FILE *in, unsigned max_side, FILE *out);
#endif
