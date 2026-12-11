/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#ifndef BYTESWAP16_H
#define BYTESWAP16_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The functions below process len 16-bit words. in and out have no alignment
 * requirement and may be the same buffer, but must not partially overlap. */

/* Swap the two bytes of every word, whatever the host byte order. */
void byteswap16(const void *in, void *out, size_t len);

/* Convert between big-endian (network order) and host order, in either direction:
 * a byte swap on little-endian hosts, a copy on big-endian hosts. */
void byteswap16_be(const void *in, void *out, size_t len);

/* Convert between little-endian and host order, in either direction:
 * a copy on little-endian hosts, a byte swap on big-endian hosts. */
void byteswap16_le(const void *in, void *out, size_t len);

#ifdef __cplusplus
}
#endif

#endif
