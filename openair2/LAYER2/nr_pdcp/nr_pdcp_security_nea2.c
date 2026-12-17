/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include "openair3/SECU/aes_128_ctr.h"
#include "common/utils/assertions.h"
#include "common/utils/utils.h"

#include "nr_pdcp_security_nea2.h"

#include <arpa/inet.h>

/* One context per DIRECTION: ciphering and deciphering of an entity never share one. */
typedef struct {
  aes_128_ctr_ctx_t *dir[2];
} nea2_ctx_t;

stream_security_context_t *nr_pdcp_security_nea2_init(unsigned char *ciphering_key)
{
  nea2_ctx_t *ctx = calloc_or_fail(1, sizeof(*ctx));
  for (int d = 0; d < 2; d++)
    ctx->dir[d] = aes_128_ctr_init(ciphering_key);
  return (stream_security_context_t *)ctx;
}

void nr_pdcp_security_nea2_cipher(stream_security_context_t *security_context, unsigned char *buffer, int length, int bearer, uint32_t count, int direction)
{
  DevAssert(security_context != NULL);
  DevAssert(buffer != NULL);
  DevAssert(length > 0);
  DevAssert(bearer > -1 && bearer < 32);
  DevAssert(direction > -1 && direction < 2);

  nea2_ctx_t *ctx = (nea2_ctx_t *)security_context;
  iv16_t iv = {.d = {.count = htonl(count), .bearer = bearer - 1, .direction = direction}};
  aes_128_ctr_in_place(ctx->dir[direction], iv.iv, buffer, length);
}

void nr_pdcp_security_nea2_free_security(stream_security_context_t *security_context)
{
  nea2_ctx_t *ctx = (nea2_ctx_t *)security_context;
  for (int d = 0; d < 2; d++)
    aes_128_ctr_free(ctx->dir[d]);
  free(ctx);
}
