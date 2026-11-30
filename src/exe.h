#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The original FACEOFF.EXE, un-EXEPACKed in memory, so the port can read the
 * game's own tables (font, text, animation data) at runtime instead of
 * shipping copies of them. Addresses are the same as in docs/ and tools/. */

bool exe_load(const char *path);
void exe_free(void);

const uint8_t *exe_image(size_t *size);         /* whole load image */
const uint8_t *exe_ds(unsigned off);            /* DGROUP (DS = 2016) + off */
int16_t        exe_ds_i16(unsigned off);
uint16_t       exe_ds_u16(unsigned off);
const char    *exe_ds_str(unsigned off);        /* NUL-terminated string in DS */

#define EXE_DS_SEG 0x2016
