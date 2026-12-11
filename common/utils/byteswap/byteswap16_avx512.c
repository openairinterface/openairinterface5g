/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include <stdint.h>
#include <simde/x86/avx512.h>
#include "byteswap16.h"

void byteswap16(const void *in, void *out, size_t len)
{
  const uint8_t *src = in;
  uint8_t *dst = out;
  /* swap the two bytes of each 16-bit lane */
  const simde__m512i mask = simde_mm512_broadcast_i32x4(simde_mm_set_epi64x(0x0e0f0c0d0a0b0809LL, 0x0607040502030001LL));
  size_t i = 0;
  for (; i + 32 <= len; i += 32) {
    simde__m512i v = simde_mm512_loadu_si512(src + 2 * i);
    simde_mm512_storeu_si512(dst + 2 * i, simde_mm512_shuffle_epi8(v, mask));
  }
  if (i < len) {
    /* the remaining 1..31 words go through a masked load and store */
    const simde__mmask32 tail = (simde__mmask32)((1ULL << (len - i)) - 1);
    simde__m512i v = simde_mm512_maskz_loadu_epi16(tail, src + 2 * i);
    simde_mm512_mask_storeu_epi16(dst + 2 * i, tail, simde_mm512_shuffle_epi8(v, mask));
  }
}
