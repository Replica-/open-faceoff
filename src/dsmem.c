#include "dsmem.h"

#include "exe.h"

uint8_t g_ds[0x10000];

void ds_init(void) {
  size_t size = 0;
  const uint8_t *img = exe_image(&size);
  size_t base = (size_t)EXE_DS_SEG * 16;
  memset(g_ds, 0, sizeof g_ds);
  if (img && size > base) {
    size_t n = size - base;
    if (n > sizeof g_ds) n = sizeof g_ds;
    memcpy(g_ds, img + base, n);
  }
}
