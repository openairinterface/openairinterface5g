/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

/*!
 * \brief Unpack the 32-segment bit-sliced interleaver output of the CUDA LDPC encoder into a packed bit stream
 */

#include <stdbool.h>
#include "ldpc_unpack_output_cuda32.h"

#ifdef NR_UNPACK_OUTPUT_LDPC32_SIMD
#if defined(__AVX2__)
#include "PHY/sse_intrin.h"
#elif defined(__aarch64__)
#include <arm_neon.h>
#endif
#endif

void nr_unpack_output_ldpc32_scalar(const uint32_t *f,
                                    uint32_t E,
                                    const uint32_t *f2,
                                    uint32_t E2,
                                    uint32_t E2_first_segment32,
                                    uint32_t E2_first_segment,
                                    uint32_t nb_segments,
                                    uint8_t *output)
{
  uint32_t *output_p = (uint32_t *)output;
  uint32_t bit_index = 0;
  for (uint32_t s = 0; s < nb_segments; s++) {
    const bool first = s < E2_first_segment;
    const uint32_t len = first ? E : E2;
    const uint32_t *fp = first ? f + (s >> 5) * E : f2 + ((s >> 5) - E2_first_segment32) * E2;
    const uint32_t segpos = 1U << (s & 31);
    for (uint32_t i = 0; i < len; i++) {
      output_p[bit_index >> 5] |= (uint32_t)((fp[i] & segpos) != 0) << (bit_index & 31);
      bit_index++;
    }
  }
}

#ifdef NR_UNPACK_OUTPUT_LDPC32_SIMD

/* Gather bit s2 of p[0..31] into one word. p has no alignment requirement: segment slices start at
 * multiples of E words, which are not vector aligned in general. */
#ifdef __AVX2__
typedef struct {
  simde__m128i lshift;
} gather_ctx_t;

static inline void gather_init(gather_ctx_t *ctx)
{
  (void)ctx;
}

static inline void gather_set_bit(gather_ctx_t *ctx, int s2)
{
  ctx->lshift = simde_mm_cvtsi32_si128(31 - s2);
}

static inline uint32_t gather_bit32(const uint32_t *p, const gather_ctx_t *ctx)
{
  const simde__m128i lshift = ctx->lshift;
  const uint32_t m0 = (uint32_t)simde_mm256_movemask_ps(
      simde_mm256_castsi256_ps(simde_mm256_sll_epi32(simde_mm256_loadu_si256((const simde__m256i *)(p + 0)), lshift)));
  const uint32_t m1 = (uint32_t)simde_mm256_movemask_ps(
      simde_mm256_castsi256_ps(simde_mm256_sll_epi32(simde_mm256_loadu_si256((const simde__m256i *)(p + 8)), lshift)));
  const uint32_t m2 = (uint32_t)simde_mm256_movemask_ps(
      simde_mm256_castsi256_ps(simde_mm256_sll_epi32(simde_mm256_loadu_si256((const simde__m256i *)(p + 16)), lshift)));
  const uint32_t m3 = (uint32_t)simde_mm256_movemask_ps(
      simde_mm256_castsi256_ps(simde_mm256_sll_epi32(simde_mm256_loadu_si256((const simde__m256i *)(p + 24)), lshift)));
  return m0 | (m1 << 8) | (m2 << 16) | (m3 << 24);
}
#elif defined(__aarch64__)
typedef struct {
  uint32x4_t mask[8];
  uint32x4_t bit_mask;
} gather_ctx_t;

static inline void gather_init(gather_ctx_t *ctx)
{
  static const uint32_t m0[4] = {1u, 2u, 4u, 8u};
  ctx->mask[0] = vld1q_u32(m0);
  for (int j = 1; j < 8; j++)
    ctx->mask[j] = vshlq_n_u32(ctx->mask[j - 1], 4);
}

static inline void gather_set_bit(gather_ctx_t *ctx, int s2)
{
  ctx->bit_mask = vdupq_n_u32(1U << s2);
}

static inline uint32_t gather_bit32(const uint32_t *p, const gather_ctx_t *ctx)
{
  const uint32x4_t bit_mask = ctx->bit_mask;
  uint32x4_t a0 = vandq_u32(vtstq_u32(vld1q_u32(p + 0), bit_mask), ctx->mask[0]);
  uint32x4_t a1 = vandq_u32(vtstq_u32(vld1q_u32(p + 4), bit_mask), ctx->mask[1]);
  a0 = vbslq_u32(ctx->mask[2], vtstq_u32(vld1q_u32(p + 8), bit_mask), a0);
  a1 = vbslq_u32(ctx->mask[3], vtstq_u32(vld1q_u32(p + 12), bit_mask), a1);
  a0 = vbslq_u32(ctx->mask[4], vtstq_u32(vld1q_u32(p + 16), bit_mask), a0);
  a1 = vbslq_u32(ctx->mask[5], vtstq_u32(vld1q_u32(p + 20), bit_mask), a1);
  a0 = vbslq_u32(ctx->mask[6], vtstq_u32(vld1q_u32(p + 24), bit_mask), a0);
  a1 = vbslq_u32(ctx->mask[7], vtstq_u32(vld1q_u32(p + 28), bit_mask), a1);
  return vaddvq_u32(vorrq_u32(a0, a1)); // lanes hold disjoint bits
}
#endif

/* OR the n low bits of w into the output stream at bit_index, without touching words past the last bit */
static inline void put_bits(uint32_t *output_p, uint32_t *bit_index, uint32_t w, uint32_t n)
{
  const uint32_t b = *bit_index & 31;
  output_p[*bit_index >> 5] |= w << b;
  if (b + n > 32)
    output_p[(*bit_index >> 5) + 1] |= w >> (32 - b);
  *bit_index += n;
}

void nr_unpack_output_ldpc32_simd(const uint32_t *f,
                                  uint32_t E,
                                  const uint32_t *f2,
                                  uint32_t E2,
                                  uint32_t E2_first_segment32,
                                  uint32_t E2_first_segment,
                                  uint32_t nb_segments,
                                  uint8_t *output)
{
  gather_ctx_t ctx;
  gather_init(&ctx);
  uint32_t *output_p = (uint32_t *)output;
  uint32_t bit_index = 0;
  for (uint32_t s = 0; s < nb_segments; s++) {
    const bool first = s < E2_first_segment;
    const uint32_t len = first ? E : E2;
    const uint32_t *fp = first ? f + (s >> 5) * E : f2 + ((s >> 5) - E2_first_segment32) * E2;
    const int s2 = s & 31;
    gather_set_bit(&ctx, s2);
    const uint32_t n_full = len >> 5;
    const uint32_t b = bit_index & 31;
    uint32_t *out = output_p + (bit_index >> 5);
    if (b == 0) {
      for (uint32_t k = 0; k < n_full; k++)
        out[k] |= gather_bit32(fp + 32 * k, &ctx);
    } else if (n_full > 0) {
      const uint32_t rb = 32 - b;
      uint32_t w = gather_bit32(fp, &ctx);
      out[0] |= w << b;
      uint32_t carry = w >> rb;
      for (uint32_t k = 1; k < n_full; k++) {
        w = gather_bit32(fp + 32 * k, &ctx);
        out[k] |= carry | (w << b);
        carry = w >> rb;
      }
      // b >= 1 so the last full chunk spills at least one bit into out[n_full]
      out[n_full] |= carry;
    }
    bit_index += n_full << 5;
    const uint32_t rem = len & 31;
    if (rem) {
      const uint32_t segpos = 1U << s2;
      const uint32_t *tail = fp + (n_full << 5);
      uint32_t w = 0;
      for (uint32_t t = 0; t < rem; t++)
        w |= (uint32_t)((tail[t] & segpos) != 0) << t;
      put_bits(output_p, &bit_index, w, rem);
    }
  }
}

#endif

void nr_unpack_output_ldpc32(const uint32_t *f,
                             uint32_t E,
                             const uint32_t *f2,
                             uint32_t E2,
                             uint32_t E2_first_segment32,
                             uint32_t E2_first_segment,
                             uint32_t nb_segments,
                             uint8_t *output)
{
#ifdef NR_UNPACK_OUTPUT_LDPC32_SIMD
  nr_unpack_output_ldpc32_simd(f, E, f2, E2, E2_first_segment32, E2_first_segment, nb_segments, output);
#else
  nr_unpack_output_ldpc32_scalar(f, E, f2, E2, E2_first_segment32, E2_first_segment, nb_segments, output);
#endif
}
