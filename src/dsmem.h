#pragma once
#include <stdint.h>
#include <string.h>

/* The original program's data segment (DGROUP, DS = 2016), 64 KB, initialised
 * from the user's FACEOFF.EXE (initialised data + zeroed BSS).
 *
 * Ported match code works on this copy at the same offsets as the original, so
 * the game's own tables are used as-is and every function can be checked
 * against its listing (`python tools/disasm.py --show SEG:OFF`). Offsets in
 * comments are DS offsets; record pointers are 16-bit DS offsets as well.
 *
 * Far pointers (sprites, pictures, buffers) don't exist here: code that needs
 * them keeps its own C tables keyed by the DS offset of the far pointer. */

extern uint8_t g_ds[0x10000];

void ds_init(void); /* copy DGROUP from the loaded EXE (exe_load first) */

static inline uint8_t  ds_u8(unsigned off)  { return g_ds[off & 0xffff]; }
static inline int8_t   ds_s8(unsigned off)  { return (int8_t)g_ds[off & 0xffff]; }
static inline uint16_t ds_u16(unsigned off) { return (uint16_t)(g_ds[off & 0xffff] | g_ds[(off + 1) & 0xffff] << 8); }
static inline int16_t  ds_s16(unsigned off) { return (int16_t)ds_u16(off); }
static inline uint32_t ds_u32(unsigned off) { return ds_u16(off) | (uint32_t)ds_u16(off + 2) << 16; }

static inline void ds_w8(unsigned off, unsigned v)  { g_ds[off & 0xffff] = (uint8_t)v; }
static inline void ds_w16(unsigned off, unsigned v) { g_ds[off & 0xffff] = (uint8_t)v; g_ds[(off + 1) & 0xffff] = (uint8_t)(v >> 8); }
static inline void ds_w32(unsigned off, uint32_t v) { ds_w16(off, v & 0xffff); ds_w16(off + 2, v >> 16); }
