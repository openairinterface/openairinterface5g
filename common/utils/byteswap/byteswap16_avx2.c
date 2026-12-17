/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include <stdint.h>
#include <string.h>
#include <simde/x86/avx2.h>
#include "byteswap16.h"

void byteswap16(const void *in, void *out, size_t len)
{
  const uint8_t *src = in;
  uint8_t *dst = out;
  /* swap the two bytes of each 16-bit lane */
  const simde__m128i mask128 = simde_mm_set_epi64x(0x0e0f0c0d0a0b0809LL, 0x0607040502030001LL);
  const simde__m256i mask256 = simde_mm256_broadcastsi128_si256(mask128);
  size_t i = 0;
  for (; i + 16 <= len; i += 16) {
    simde__m256i v = simde_mm256_loadu_si256((const simde__m256i *)(src + 2 * i));
    simde_mm256_storeu_si256((simde__m256i *)(dst + 2 * i), simde_mm256_shuffle_epi8(v, mask256));
  }
  if (i + 8 <= len) {
    simde__m128i v = simde_mm_loadu_si128((const simde__m128i *)(src + 2 * i));
    simde_mm_storeu_si128((simde__m128i *)(dst + 2 * i), simde_mm_shuffle_epi8(v, mask128));
    i += 8;
  }
  for (; i < len; i++) {
    uint16_t w;
    memcpy(&w, src + 2 * i, sizeof(w));
    w = __builtin_bswap16(w);
    memcpy(dst + 2 * i, &w, sizeof(w));
  }
}
