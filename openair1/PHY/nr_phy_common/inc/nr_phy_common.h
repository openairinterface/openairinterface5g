/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#ifndef __NR_PHY_COMMON__H__
#define __NR_PHY_COMMON__H__

#include "common/platform_types.h"
#include "common/utils/nr/nr_common.h"
#include "PHY/defs_nr_common.h"

typedef struct {
  /// bit mask of PT-RS ofdm symbol indicies
  uint16_t ptrs_symbols;
  int n_ptrs;
} nr_ptrs_info_t;

/* Upper bound on coded bits G of a codeword over nb_rb PRBs (TS 38.212 5.4.2.1): all REs of the slot at max Qm */
static inline uint32_t nr_max_coded_bits(int nb_rb, int nb_symbols, int nb_layers)
{
  return (uint32_t)nb_symbols * nb_rb * NR_NB_SC_PER_RB * NR_MAX_QM * nb_layers;
}

uint32_t nr_get_G(uint16_t nb_rb,
                  uint16_t nb_symb_sch,
                  uint8_t nb_re_dmrs,
                  uint16_t length_dmrs,
                  uint32_t unav_res,
                  uint8_t Qm,
                  uint8_t Nl);
uint32_t nr_get_G_SL(uint16_t nb_rb, uint16_t nb_symb_sch, uint8_t nb_re_dmrs, uint16_t length_dmrs, uint8_t sci1_dmrs_overlap, uint16_t sci1_re, uint16_t sci1_rb, uint16_t sci2_re, uint16_t csi_rs_re, uint8_t Qm, uint8_t Nl);
int nr_get_E(uint32_t G, uint8_t C, uint8_t Qm, uint8_t Nl, uint8_t r);
void nr_group_sequence_hopping(pucch_GroupHopping_t PUCCH_GroupHopping,
                               uint32_t n_id,
                               int n_hop,
                               int nr_slot_tx,
                               uint8_t *u,
                               uint8_t *v);

double nr_cyclic_shift_hopping(uint32_t n_id,
                               uint8_t m0,
                               uint8_t mcs,
                               uint8_t lnormal,
                               uint8_t lprime,
                               int nr_slot_tx);

int nr_pucch0_lut_index(NR_PUCCH0_LUT_t *lut, uint16_t hopping_id, uint8_t numerology);
void nr_codeword_scrambling(uint8_t *in,
                            uint32_t size,
                            uint8_t q,
                            uint32_t Nid,
                            uint32_t n_RNTI,
                            uint32_t* out);
void nr_codeword_unscrambling(int16_t* llr, uint32_t size, uint8_t q, uint32_t Nid, uint32_t n_RNTI);
/// scrambling sequence of a codeword of size bits, as bits in 32-bit words (a gold_cache() entry of the calling thread)
const uint32_t *nr_codeword_scrambling_gold(uint32_t size, uint8_t q, uint32_t Nid, uint32_t n_RNTI);
/// expands nwords words of a scrambling sequence into s, +1 or -1 per bit (32 * nwords values, s 16 bytes aligned)
void nr_codeword_unscrambling_expand(const uint32_t *seq, int nwords, int16_t *s);
void init_byte2m128i(void);
void freq2time(uint16_t ofdm_symbol_size, int16_t *freq_signal, int16_t *time_signal);
int nr_idft_prescale_shift(const c16_t *x, int n);
void nr_est_delay(int ofdm_symbol_size, const c16_t *ls_est, c16_t *ch_estimates_time, delay_t *delay);
unsigned int nr_get_tx_amp(int power_dBm, int power_max_dBm, int total_nb_rb, int nb_rb);
void nr_fo_compensation(double fo_Hz, int samples_per_ms, int sample_offset, const c16_t *rxdata_in, c16_t *rxdata_out, int size);
void nr_channel_level(const int size_est,
                      const c16_t ch_estimates_ext[][size_est],
                      const int nb_rx,
                      int32_t avg[nb_rx],
                      const uint32_t len);
void nr_scale_channel(int size, int ch_estimates_ext[][size], int symb, uint32_t len, int nrOfLayers, int nb_rx, int shift_ch_ext);
uint32_t build_csi_overlap_bitmap(int row, int l0, int l1, int density, int freq_domain, int dlsch_symbol);
int nr_get_ssb_start_sc(int scs,
                        int ssb_offset_point_a,
                        int ssb_sco,
                        frequency_range_t freq_range);

void get_s1_s2(int *s1, int *s2, int rbsize, int nr_symbols, int start_symb, uint16_t dmrs_symb_pos, uint16_t ptrs_symb, int n_ptrs);
double get_beta_offset_harq_ack(uint8_t beta_offset_index);
double get_beta_offset_csi(const uint8_t beta_offset_idx);
double get_alpha_scaling_value(uint8_t alpha_scaling);
uint32_t get_Qd(const uint32_t ouci,
                double beta,
                double alpha,
                const uint32_t eff_bits,
                const uint32_t s1,
                const uint32_t s2,
                const uint32_t sub);
#endif
