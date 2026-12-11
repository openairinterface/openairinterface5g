/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include <stdint.h>
#include <string.h>
#include <arm_neon.h>
#include "byteswap16.h"

void byteswap16(const void *in, void *out, size_t len)
{
  const uint8_t *src = in;
  uint8_t *dst = out;
  size_t i = 0;
  for (; i + 16 <= len; i += 16) {
    uint8x16_t v0 = vld1q_u8(src + 2 * i);
    uint8x16_t v1 = vld1q_u8(src + 2 * i + 16);
    vst1q_u8(dst + 2 * i, vrev16q_u8(v0));
    vst1q_u8(dst + 2 * i + 16, vrev16q_u8(v1));
  }
  if (i + 8 <= len) {
    vst1q_u8(dst + 2 * i, vrev16q_u8(vld1q_u8(src + 2 * i)));
    i += 8;
  }
  if (i + 4 <= len) {
    vst1_u8(dst + 2 * i, vrev16_u8(vld1_u8(src + 2 * i)));
    i += 4;
  }
  for (; i < len; i++) {
    uint16_t w;
    memcpy(&w, src + 2 * i, sizeof(w));
    w = __builtin_bswap16(w);
    memcpy(dst + 2 * i, &w, sizeof(w));
  }
}
