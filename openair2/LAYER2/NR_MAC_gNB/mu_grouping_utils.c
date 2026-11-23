/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include "mu_grouping_utils.h"
#include "LAYER2/NR_MAC_gNB/mac_proto.h"
#include <math.h>
#include "PHY/sse_intrin.h"

/* Fills one direction with the channel of each layer after the precoder w[layer][port]: sum over the
 * ports u of h[u][g][p] * w[l][u], normalized per PRG and layer. Without w, the layers are the ports
 * and h is taken as is. channel_matrix is the SRS report, [port][gNB antenna][PRG]. */
static void store_srs_channel(nr_srs_dir_channel_t *dir,
                              const c16_t *channel_matrix,
                              int nu,
                              int ng,
                              int nprg,
                              int rank,
                              const char w[rank][nu])
{
  // the reports of a UE usually have the same geometry: the buffer of the previous one is reused if large enough
  const uint32_t size = rank * ng * nprg;
  if (size > dir->size) {
    free16(dir->h, 0);
    // aligned for the vector loads of the correlation
    dir->h = malloc16_clear_or_fail(size * sizeof(*dir->h));
    dir->size = size;
  }
  cf_t *h = dir->h;
  int num_valid = 0;
  for (int l = 0; l < rank; l++) {
    cf_t *hl = h + l * ng * nprg;
    for (int p = 0; p < nprg; p++) {
      int32_t eff_r[ng];
      int32_t eff_i[ng];
      int64_t norm = 0;
      for (int g = 0; g < ng; g++) {
        if (!w) {
          const c16_t x = channel_matrix[(l * ng + g) * nprg + p];
          eff_r[g] = x.r;
          eff_i[g] = x.i;
        } else {
          eff_r[g] = eff_i[g] = 0;
          for (int u = 0; u < nu; u++) {
            const c16_t hw = nr_h_times_w(channel_matrix[(u * ng + g) * nprg + p], w[l][u]);
            eff_r[g] += hw.r;
            eff_i[g] += hw.i;
          }
        }
        norm += (int64_t)eff_r[g] * eff_r[g] + (int64_t)eff_i[g] * eff_i[g];
      }
      if (norm == 0) {
        for (int g = 0; g < ng; g++)
          hl[g * nprg + p] = (cf_t){0};
        continue;
      }
      num_valid++;
      const float scale = 1.0f / sqrtf((float)norm);
      for (int g = 0; g < ng; g++)
        hl[g * nprg + p] = (cf_t){.r = eff_r[g] * scale, .i = eff_i[g] * scale};
    }
  }
  dir->rank = num_valid > 0 ? rank : 0;
}

/* Stores the SRS channel estimate of a UE: for UL, the effective channel after the precoder of the
 * selected rank and TPMI. */
void nr_srs_channel_update(nr_srs_channel_t *ch,
                           const c16_t *channel_matrix,
                           int nu,
                           int ng,
                           int nprg,
                           int ul_ri,
                           long transform_precoding,
                           uint8_t tpmi,
                           frame_t frame,
                           slot_t slot)
{
  ch->frame = frame;
  ch->slot = slot;
  ch->ng = ng;
  ch->nu = nu;
  ch->nprg = nprg;

  // Store SRS for DL MU-MIMO
  // store_srs_channel(&ch->dir[NR_DL], channel_matrix, nu, ng, nprg, nu, NULL);

  // Store SRS for UL MU-MIMO
  if (ul_ri > 1) {
    ch->dir[NR_UL].rank = 0;
    return;
  }
  const int rank = ul_ri + 1;
  char w[rank][nu];
  for (int l = 0; l < rank; l++)
    for (int u = 0; u < nu; u++)
      w[l][u] = get_precoder_matrix_coef(ul_ri, nu, transform_precoding, tpmi, u, l);
  store_srs_channel(&ch->dir[NR_UL], channel_matrix, nu, ng, nprg, rank, w);
}

void nr_srs_channel_free(nr_srs_channel_t *ch)
{
  for (int d = 0; d < 2; d++)
    free16(ch->dir[d].h, 0);
  memset(ch->dir, 0, sizeof(ch->dir));
}

#define NR_SRS_CORR_ANTENNA_BLOCK 16

/* Maximum over the PRGs of the cross-correlation coefficient |h_a^H h_b| / (|h_a| |h_b|) of two
 * layer channels [ng][nprg]: one aligned PRG is enough to reject a pair. */
static float layer_correlation(const cf_t *a, const cf_t *b, int ng, int nprg)
{
  const float *ha = (const float *)a;
  const float *hb = (const float *)b;
  // per PRG, interleaved: [ar br, ai bi] and [ar bi, ai br]
  float ab[2 * nprg] __attribute__((aligned(32)));
  float ab_swap[2 * nprg] __attribute__((aligned(32)));
  memset(ab, 0, sizeof(ab));
  memset(ab_swap, 0, sizeof(ab_swap));
  simde__m256 *vab = (simde__m256 *)ab;
  simde__m256 *vab_swap = (simde__m256 *)ab_swap;
  const int num_blocks = nprg / 4;
  // blocks of antennas: few enough rows read at once for the prefetcher, accumulated in registers
  for (int g0 = 0; g0 < ng; g0 += NR_SRS_CORR_ANTENNA_BLOCK) {
    const int g1 = min(g0 + NR_SRS_CORR_ANTENNA_BLOCK, ng);
    for (int k = 0; k < num_blocks; k++) {
      simde__m256 acc = vab[k];
      simde__m256 acc_swap = vab_swap[k];
      for (int g = g0; g < g1; g++) {
        const simde__m256 va = simde_mm256_loadu_ps(ha + 2 * g * nprg + 8 * k);
        const simde__m256 vb = simde_mm256_loadu_ps(hb + 2 * g * nprg + 8 * k);
        acc = simde_mm256_add_ps(acc, simde_mm256_mul_ps(va, vb));
        // b with its real and imaginary parts swapped
        acc_swap = simde_mm256_add_ps(acc_swap, simde_mm256_mul_ps(va, simde_mm256_permute_ps(vb, 0xB1)));
      }
      vab[k] = acc;
      vab_swap[k] = acc_swap;
    }
  }
  for (int g = 0; g < ng; g++) {
    for (int i = 8 * num_blocks; i < 2 * nprg; i++) {
      ab[i] += ha[2 * g * nprg + i] * hb[2 * g * nprg + i];
      ab_swap[i] += ha[2 * g * nprg + i] * hb[2 * g * nprg + (i ^ 1)];
    }
  }
  float rho2_max = 0.0f;
  for (int p = 0; p < nprg; p++) {
    // conj(h_a) * h_b
    const float cross_re = ab[2 * p] + ab[2 * p + 1];
    const float cross_im = ab_swap[2 * p] - ab_swap[2 * p + 1];
    rho2_max = max(rho2_max, cross_re * cross_re + cross_im * cross_im);
  }
  // PRGs without a channel are 0 and do not raise the maximum: 0 means the UEs share no measured PRG
  if (rho2_max == 0)
    return 1.0f;
  return rho2_max < 1.0f ? sqrtf(rho2_max) : 1.0f;
}

// Correlation of the rank-1 channels of two UEs in direction dir (NR_DL or NR_UL)
float nr_srs_pair_correlation(const nr_srs_channel_t *a, const nr_srs_channel_t *b, int dir)
{
  DevAssert(a->dir[dir].rank == 1 && b->dir[dir].rank == 1);
  if (a->ng != b->ng || a->nprg != b->nprg) {
    LOG_E(NR_MAC, "SRS geometry mismatch (rx antennas %u/%u, PRGs %u/%u)\n", a->ng, b->ng, a->nprg, b->nprg);
    return 1.0f;
  }
  return layer_correlation(a->dir[dir].h, b->dir[dir].h, a->ng, a->nprg);
}
