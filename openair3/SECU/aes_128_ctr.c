/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

// TS 133 401 pag. 88

#include "aes_128_ctr.h"
#include "common/utils/assertions.h"
#include <limits.h>
#include <openssl/aes.h>
#include <openssl/err.h>
#include <openssl/evp.h>

void aes_128_ctr(const aes_128_t* k_iv, byte_array_t msg, size_t len_out, uint8_t out[len_out])
{
  DevAssert(k_iv != NULL);

  DevAssert(sizeof(iv16_t) == AES_BLOCK_SIZE);
  DevAssert(k_iv->type == AES_INITIALIZATION_VECTOR_16);

  // Create and initialise the context
  EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
  DevAssert(ctx != NULL);

  // Set IV length if default 12 bytes (96 bits) is not appropriate
  // int rc = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_CTR_SET_IVLEN, 16, NULL))

  // Initialise the encryption operation.
  int rc = EVP_EncryptInit_ex(ctx, EVP_aes_128_ctr(), NULL, k_iv->key, k_iv->iv16.iv);
  DevAssert(rc == 1);

  OPENSSL_assert(EVP_CIPHER_CTX_iv_length(ctx) == AES_BLOCK_SIZE);

  int len_ev = 0;
  rc = EVP_EncryptUpdate(ctx, out, &len_ev, msg.buf, msg.len);
  AssertFatal(!(len_ev > len_out), "Buffer overflow");

  // Finalise the encryption. Normally ciphertext bytes may be written at
  // this stage, but this does not occur in GCM mode
  rc = EVP_EncryptFinal_ex(ctx, out + len_ev, &len_ev);
  DevAssert(rc == 1);

  // Get the tag
  // rc == EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, tag))
  EVP_CIPHER_CTX_free(ctx);
}

aes_128_ctr_ctx_t *aes_128_ctr_init(const uint8_t key[16])
{
  DevAssert(key != NULL);
  EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
  AssertFatal(ctx != NULL, "EVP_CIPHER_CTX_new() failed\n");
  int rc = EVP_EncryptInit_ex(ctx, EVP_aes_128_ctr(), NULL, key, NULL);
  AssertFatal(rc == 1, "EVP_EncryptInit_ex() failed\n");
  return (aes_128_ctr_ctx_t *)ctx;
}

void aes_128_ctr_in_place(aes_128_ctr_ctx_t *ctx, const uint8_t iv[16], uint8_t *buf, size_t len)
{
  DevAssert(len <= INT_MAX);
  EVP_CIPHER_CTX *evp = (EVP_CIPHER_CTX *)ctx;
  /* keeps the key schedule, restarts the counter at iv */
  int rc = EVP_EncryptInit_ex(evp, NULL, NULL, NULL, iv);
  DevAssert(rc == 1);
  int out_len = 0;
  rc = EVP_EncryptUpdate(evp, buf, &out_len, buf, len);
  DevAssert(rc == 1 && (size_t)out_len == len);
}

void aes_128_ctr_free(aes_128_ctr_ctx_t *ctx)
{
  EVP_CIPHER_CTX_free((EVP_CIPHER_CTX *)ctx);
}
