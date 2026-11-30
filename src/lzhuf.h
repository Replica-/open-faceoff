#pragma once
#include <stddef.h>
#include <stdint.h>

/* LZHUF decoder for FACE OFF! packed files (.PMC/.PMS/.PMU/.PAK ...):
 * uint32 LE unpacked size + LZHUF bitstream. Matches the game's variant,
 * which never rebuilds the Huffman tree. See docs/formats.md. */

/* Decode `in` (whole file). Returns a malloc'd buffer and sets *out_size, or NULL on error. */
uint8_t *lzhuf_unpack(const uint8_t *in, size_t in_size, size_t *out_size);

/* Read a whole file. Returns a malloc'd buffer or NULL. */
uint8_t *file_read_all(const char *path, size_t *size);

/* file_read_all + lzhuf_unpack. */
uint8_t *lzhuf_load_file(const char *path, size_t *out_size);
