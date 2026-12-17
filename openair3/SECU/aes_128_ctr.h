/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#ifndef AES_128_CTR_OAI_H
#define AES_128_CTR_OAI_H

#include "aes_128.h"
#include "common/utils/ds/byte_array.h"
#include <endian.h>
#include <stdint.h>
#include <stdlib.h>

void aes_128_ctr(const aes_128_t* k_iv, byte_array_t msg, size_t len_out, uint8_t out[len_out]);

/* AES-128-CTR with the key set once: only the IV changes per message. Calls on one context
 * must be serialized. */
typedef struct aes_128_ctr_ctx_s aes_128_ctr_ctx_t;

aes_128_ctr_ctx_t *aes_128_ctr_init(const uint8_t key[16]);
void aes_128_ctr_in_place(aes_128_ctr_ctx_t *ctx, const uint8_t iv[16], uint8_t *buf, size_t len);
void aes_128_ctr_free(aes_128_ctr_ctx_t *ctx);

#endif
