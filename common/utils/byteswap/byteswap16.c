/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include <string.h>
#include "byteswap16.h"

static void copy16(const void *in, void *out, size_t len)
{
  if (in != out)
    memmove(out, in, len * sizeof(unsigned short));
}

void byteswap16_be(const void *in, void *out, size_t len)
{
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  byteswap16(in, out, len);
#else
  copy16(in, out, len);
#endif
}

void byteswap16_le(const void *in, void *out, size_t len)
{
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  copy16(in, out, len);
#else
  byteswap16(in, out, len);
#endif
}
