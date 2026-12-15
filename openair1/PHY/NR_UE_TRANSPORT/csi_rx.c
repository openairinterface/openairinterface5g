/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

/***********************************************************************
*
* FILENAME    :  csi_rx.c
*
* MODULE      :
*
* DESCRIPTION :  function to receive the channel state information
*
************************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "executables/nr-softmodem-common.h"
#include "nr_transport_proto_ue.h"
#include "nr_phy_common_csi_rs.h"
#include "nr_phy_common.h"
#include "nr_csi_pmi.h"
#include "PHY/NR_REFSIG/nr_refsig.h"
#include "common/utils/nr/nr_common.h"
#include "PHY/nr_phy_common/inc/filt16a_32.h"

//#define NR_CSIRS_DEBUG
//#define NR_CSIIM_DEBUG

bool is_csi_rs_in_symbol(const fapi_nr_dl_config_csirs_pdu_rel15_t csirs_config_pdu, const int symbol) {

  bool ret = false;

  // 38.211-Table 7.4.1.5.3-1: CSI-RS locations within a slot
  switch(csirs_config_pdu.row){
    case 1:
    case 2:
    case 3:
    case 4:
    case 6:
    case 9:
      if(symbol == csirs_config_pdu.symb_l0) {
        ret = true;
      }
      break;
    case 5:
    case 7:
    case 8:
    case 10:
    case 11:
    case 12:
      if(symbol == csirs_config_pdu.symb_l0 || symbol == (csirs_config_pdu.symb_l0+1) ) {
        ret = true;
      }
      break;
    case 13:
    case 14:
    case 16:
    case 17:
      if(symbol == csirs_config_pdu.symb_l0 || symbol == (csirs_config_pdu.symb_l0+1) ||
          symbol == csirs_config_pdu.symb_l1 || symbol == (csirs_config_pdu.symb_l1+1)) {
        ret = true;
      }
      break;
    case 15:
    case 18:
      if(symbol == csirs_config_pdu.symb_l0 || symbol == (csirs_config_pdu.symb_l0+1) || symbol == (csirs_config_pdu.symb_l0+2) ) {
        ret = true;
      }
      break;
    default:
      AssertFatal(0==1, "Row %d is not valid for CSI Table 7.4.1.5.3-1\n", csirs_config_pdu.row);
  }

  return ret;
}

static int nr_get_csi_rs_signal(const PHY_VARS_NR_UE *ue,
                                const UE_nr_rxtx_proc_t *proc,
                                const fapi_nr_dl_config_csirs_pdu_rel15_t *csirs_config_pdu,
                                const nr_csi_info_t *nr_csi_info,
                                const csi_mapping_parms_t *csi_mapping,
                                const int CDM_group_size,
                                c16_t csi_rs_received_signal[][ue->frame_parms.samples_per_slot_wCP],
                                uint32_t *rsrp,
                                int *rsrp_dBm,
                                uint32_t *noise_power,
                                const c16_t rxdataF[][ue->frame_parms.samples_per_slot_wCP])
{
  const NR_DL_FRAME_PARMS *fp = &ue->frame_parms;
  uint16_t meas_count = 0;
  uint32_t rsrp_sum = 0;

  // Variables for calculating noise power
  int64_t sum_nr = 0;
  int64_t sum_nr2 = 0;
  int64_t sum_ni = 0;
  int64_t sum_ni2 = 0;
  int n_count = 0;

  for (int ant_rx = 0; ant_rx < fp->nb_antennas_rx; ant_rx++) {
    int k_prev = fp->ofdm_symbol_size;

    for (int rb = csirs_config_pdu->start_rb; rb < (csirs_config_pdu->start_rb + csirs_config_pdu->nr_of_rbs); rb++) {
      // for freq density 0.5 checks if even or odd RB
      if (csirs_config_pdu->freq_density <= 1 && csirs_config_pdu->freq_density != (rb % 2)) {
        continue;
      }

      for (int cdm_id = 0; cdm_id < csi_mapping->size; cdm_id++) {
        for (int s = 0; s < CDM_group_size; s++) {
          // loop over frequency resource elements within a group
          for (int kp = 0; kp <= csi_mapping->kprime; kp++) {
            const uint k = rb * NR_NB_SC_PER_RB + csi_mapping->koverline[cdm_id] + kp;

            // loop over time resource elements within a group
            for (int lp = 0; lp <= csi_mapping->lprime; lp++) {
              uint16_t symb = lp + csi_mapping->loverline[cdm_id];
              uint64_t symbol_offset = symb * fp->ofdm_symbol_size;
              const c16_t *rx_signal = &rxdataF[ant_rx][symbol_offset];
              c16_t *rx_csi_rs_signal = &csi_rs_received_signal[ant_rx][symbol_offset];
              rx_csi_rs_signal[k] = rx_signal[k];
              rsrp_sum += squaredMod(rx_csi_rs_signal[k]);

              meas_count++;

              // For calculating noise power
              for (int kh = k_prev + 1; kh < k; kh++) {
                sum_nr += rx_signal[kh].r;
                sum_nr2 += rx_signal[kh].r * rx_signal[kh].r;
                sum_ni += rx_signal[kh].i;
                sum_ni2 += rx_signal[kh].i * rx_signal[kh].i;
                n_count++;
              }
              k_prev = k;

#ifdef NR_CSIRS_DEBUG
              int dataF_offset = proc->nr_slot_rx * fp->samples_per_slot_wCP;
              uint16_t port_tx = s + csi_mapping->j[cdm_id] * CDM_group_size;
              c16_t *tx_csi_rs_signal = &nr_csi_info->csi_rs_generated_signal[port_tx][symbol_offset + dataF_offset];
              LOG_I(NR_PHY,
                    "l,k (%2d,%4d) |\tport_tx %d (%4d,%4d)\tant_rx %d (%4d,%4d)\n",
                    symb,
                    k,
                    port_tx + 3000,
                    tx_csi_rs_signal[k].r,
                    tx_csi_rs_signal[k].i,
                    ant_rx,
                    rx_csi_rs_signal[k].r,
                    rx_csi_rs_signal[k].i);
#else
              UNUSED(proc);
              UNUSED(nr_csi_info);
#endif
            }
          }
        }
      }
    }
  }

  *rsrp = rsrp_sum / meas_count;
  *rsrp_dBm = dB_fixed(*rsrp) + 30 - SQ15_SQUARED_NORM_FACTOR_DB
              - ((int)openair0_cfg_g[ue->rf_map.card].rx_gain[0] - (int)openair0_cfg_g[ue->rf_map.card].rx_gain_offset[0])
              - dB_fixed(fp->ofdm_symbol_size);

  *noise_power =
    sum_nr2 / n_count - (sum_nr / n_count) * (sum_nr / n_count) + sum_ni2 / n_count - (sum_ni / n_count) * (sum_ni / n_count);

#ifdef NR_CSIRS_DEBUG
  LOG_I(NR_PHY, "RSRP = %i (%i dBm)\n", *rsrp, *rsrp_dBm);
  LOG_I(NR_PHY, "Noise power estimation based on CSI-RS: %i\n", *noise_power);
#endif

  return 0;
}

static int nr_csi_rs_channel_estimation(const NR_DL_FRAME_PARMS *fp,
                                        const fapi_nr_dl_config_csirs_pdu_rel15_t *csirs_config_pdu,
                                        const nr_csi_info_t *nr_csi_info,
                                        const c16_t **csi_rs_generated_signal,
                                        const c16_t csi_rs_received_signal[][fp->samples_per_slot_wCP],
                                        const csi_mapping_parms_t *csi_mapping,
                                        const int CDM_group_size,
                                        c16_t csi_rs_ls_estimated_channel[][csi_mapping->ports][fp->ofdm_symbol_size],
                                        c16_t csi_rs_estimated_channel_freq[][csi_mapping->ports][fp->ofdm_symbol_size])
{
  const int meas_bitmap = csirs_config_pdu->measurement_bitmap;
  AssertFatal(meas_bitmap != 1, "No need to do CSI-RS channel estimation for only RSRP measurment\n");

  for (int ant_rx = 0; ant_rx < fp->nb_antennas_rx; ant_rx++) {

    /// LS channel estimation

    const uint16_t stop_rb = csirs_config_pdu->start_rb + csirs_config_pdu->nr_of_rbs;
    for (uint16_t port_tx = 0; port_tx < csi_mapping->ports; port_tx++) {
      memset(csi_rs_ls_estimated_channel[ant_rx][port_tx], 0, fp->ofdm_symbol_size * sizeof(c16_t));
    }

    for (int rb = csirs_config_pdu->start_rb; rb < stop_rb; rb++) {
      // for freq density 0.5 checks if even or odd RB
      if (csirs_config_pdu->freq_density <= 1 && csirs_config_pdu->freq_density != (rb % 2)) {
        continue;
      }

      for (int cdm_id = 0; cdm_id < csi_mapping->size; cdm_id++) {
        for (int s = 0; s < CDM_group_size; s++) {
          uint16_t port_tx = s + csi_mapping->j[cdm_id] * CDM_group_size;

          // loop over frequency resource elements within a group
          for (int kp = 0; kp <= csi_mapping->kprime; kp++) {
            const uint kinit = rb * NR_NB_SC_PER_RB;
            const uint k = kinit + csi_mapping->koverline[cdm_id] + kp;

            // loop over time resource elements within a group
            for (int lp = 0; lp <= csi_mapping->lprime; lp++) {
              uint symb = lp + csi_mapping->loverline[cdm_id];
              uint64_t symbol_offset = symb * fp->ofdm_symbol_size;
              const c16_t *tx_csi_rs_signal = &csi_rs_generated_signal[port_tx][symbol_offset];
              const c16_t *rx_csi_rs_signal = &csi_rs_received_signal[ant_rx][symbol_offset];
              c16_t tmp = c16MulConjShift(tx_csi_rs_signal[k], rx_csi_rs_signal[k], nr_csi_info->csi_rs_generated_signal_bits);
              if (csirs_config_pdu->csi_type != 0) {
                // This is not just the LS estimation for each (k,l), but also the sum of the different contributions
                // for the sake of optimizing the memory used.
                csi_rs_ls_estimated_channel[ant_rx][port_tx][kinit].r += tmp.r;
                csi_rs_ls_estimated_channel[ant_rx][port_tx][kinit].i += tmp.i;
              } else {
                // for tracking we want estimates of all sub carriers having CSI-RS
                csi_rs_ls_estimated_channel[ant_rx][port_tx][k].r = tmp.r;
                csi_rs_ls_estimated_channel[ant_rx][port_tx][k].i = tmp.i;
              }
            }
          }
        }
      }
    }

#ifdef NR_CSIRS_DEBUG
    for (int symb = 0; symb < fp->symbols_per_slot; symb++) {
      if (!is_csi_rs_in_symbol(*csirs_config_pdu, symb)) {
        continue;
      }
      for (int k = 0; k < fp->ofdm_symbol_size; k++) {
        LOG_I(NR_PHY, "l,k (%2d,%4d) | ", symb, k);
        for (uint16_t port_tx = 0; port_tx < csi_mapping->ports; port_tx++) {
          uint64_t symbol_offset = symb * fp->ofdm_symbol_size;
          c16_t *tx_csi_rs_signal = (c16_t *)&csi_rs_generated_signal[port_tx][symbol_offset + dataF_offset];
          c16_t *rx_csi_rs_signal = (c16_t *)&csi_rs_received_signal[ant_rx][symbol_offset];
          c16_t *csi_rs_ls_estimated_channel16 = csi_rs_ls_estimated_channel[ant_rx][port_tx];
          printf("port_tx %d --> ant_rx %d, tx (%4d,%4d), rx (%4d,%4d), ls (%4d,%4d) | ",
                 port_tx + 3000,
                 ant_rx,
                 tx_csi_rs_signal[k].r,
                 tx_csi_rs_signal[k].i,
                 rx_csi_rs_signal[k].r,
                 rx_csi_rs_signal[k].i,
                 csi_rs_ls_estimated_channel16[k].r,
                 csi_rs_ls_estimated_channel16[k].i);
        }
        printf("\n");
      }
    }
#endif

    /// Channel interpolation

    for (uint16_t port_tx = 0; port_tx < csi_mapping->ports; port_tx++) {
      memset(csi_rs_estimated_channel_freq[ant_rx][port_tx], 0, (fp->ofdm_symbol_size) * sizeof(c16_t));
    }

    for (int rb = csirs_config_pdu->start_rb; rb < stop_rb; rb++) {
      // for freq density 0.5 checks if even or odd RB
      if (csirs_config_pdu->freq_density <= 1 && csirs_config_pdu->freq_density != (rb % 2)) {
        continue;
      }

      uint16_t k = rb * NR_NB_SC_PER_RB;
      for (uint16_t port_tx = 0; port_tx < csi_mapping->ports; port_tx++) {
        c16_t csi_rs_ls_estimated_channel16 = csi_rs_ls_estimated_channel[ant_rx][port_tx][k];
        c16_t *csi_rs_estimated_channel16 = &csi_rs_estimated_channel_freq[ant_rx][port_tx][k];
        if (k == 0) { // Start of OFDM symbol case or first occupied subcarrier case
          multadd_real_vector_complex_scalar(filt24_start, csi_rs_ls_estimated_channel16, csi_rs_estimated_channel16, 24);
        } else if (rb == (stop_rb - 1)) { // End of OFDM symbol case or Last occupied subcarrier case
          multadd_real_vector_complex_scalar(filt24_end, csi_rs_ls_estimated_channel16, csi_rs_estimated_channel16 - 12, 24);
        } else { // Middle case
          multadd_real_vector_complex_scalar(filt24_middle, csi_rs_ls_estimated_channel16, csi_rs_estimated_channel16 - 12, 24);
        }
      }
    }

    // we need only ls estimates for tracking CSI. So stop here.
    if (meas_bitmap == 0)
      continue;

#ifdef NR_CSIRS_DEBUG
    for (int k = 0; k < fp->ofdm_symbol_size; k++) {
      int rb = k / NR_NB_SC_PER_RB;
      LOG_I(NR_PHY, "(k = %4d) |\t", k);
      for (uint16_t port_tx = 0; port_tx < csi_mapping->ports; port_tx++) {
        c16_t *csi_rs_ls_estimated_channel16 = &csi_rs_ls_estimated_channel[ant_rx][port_tx][0];
        c16_t *csi_rs_estimated_channel16 = &csi_rs_estimated_channel_freq[ant_rx][port_tx][0];
        printf("Channel port_tx %d --> ant_rx %d : ls (%4d,%4d), int (%4d,%4d) | ",
               port_tx + 3000,
               ant_rx,
               csi_rs_ls_estimated_channel16[k].r,
               csi_rs_ls_estimated_channel16[k].i,
               csi_rs_estimated_channel16[k].r,
               csi_rs_estimated_channel16[k].i);
      }
      printf("\n");
    }
#endif
  }

  return 0;
}

// Rank, PMI and codeword SINR: with PMI, Type I single-panel codebook of 2, 4, 8 or 12 ports (TS 38.214 Tables
// 5.2.2.2.1-1, -5 and -6); without, the ports of TS 38.214 Section 5.2.1.4.2
static bool nr_csi_rs_ri_pmi_sinr(int nb_antennas_rx,
                                  int N_ports,
                                  int osz,
                                  const c16_t ch_freq[][N_ports][osz],
                                  const fapi_nr_dl_config_csirs_pdu_rel15_t *cfg,
                                  int num_re_cdm,
                                  uint32_t noise,
                                  uint8_t *rank_indicator,
                                  nr_csi_pmi_t *pmi,
                                  int32_t *precoded_sinr_dB)
{
  const bool with_pmi = (cfg->measurement_bitmap & (1 << 3)) && N_ports > 1;
  if (with_pmi && cfg->codebook_n1 == 0) {
    LOG_W(NR_PHY, "PMI not implemented for %d ports with this codebook\n", N_ports);
    return false;
  }
  if (with_pmi && N_ports != 2 * cfg->codebook_n1 * cfg->codebook_n2) {
    LOG_W(NR_PHY, "PMI: %d CSI-RS ports do not match codebook N1 %d N2 %d\n", N_ports, cfg->codebook_n1, cfg->codebook_n2);
    return false;
  }
  // without PMI, layers are on the first ports only
  const int ports = with_pmi ? N_ports : min(N_ports, NR_CSI_PMI_MAX_RANK);
  // R = sum H^H H over the measured REs, upper triangle only.
  c64_t R[ports][ports];
  memset(R, 0, sizeof(R));
  int num_h_vectors = 0;
  for (int rb = cfg->start_rb; rb < cfg->start_rb + cfg->nr_of_rbs; rb++) {
    if (cfg->freq_density <= 1 && cfg->freq_density != (rb % 2))
      continue;
    int k = rb * NR_NB_SC_PER_RB;
    for (int ant_rx = 0; ant_rx < nb_antennas_rx; ant_rx++) {
      for (int i = 0; i < ports; i++)
        for (int j = i; j < ports; j++)
          R[i][j] = c64x16maddConjShift(ch_freq[ant_rx][i][k], ch_freq[ant_rx][j][k], R[i][j], 0);
    }
    num_h_vectors++;
  }
  if (num_h_vectors == 0)
    return false;
  // the LS estimate is summed over the num_re_cdm REs of a CDM group (the OCC removes the other ports) while the noise
  // is per RE: the covariance per RE is R / num_re_cdm^2
  const int num_re = num_h_vectors * num_re_cdm * num_re_cdm;

  int rank = 1;
  int sinr_dB = 0;
  if (with_pmi) {
    if (!nr_csi_ri_pmi_type1_single_panel(cfg->codebook_n1,
                                          cfg->codebook_n2,
                                          nb_antennas_rx,
                                          cfg->ri_restriction,
                                          &R[0][0],
                                          num_re,
                                          noise,
                                          cfg->codebook_subset,
                                          &rank,
                                          pmi,
                                          &sinr_dB)) {
      LOG_W(NR_PHY,
            "PMI: no precoder for %d ports allowed by RI restriction 0x%02x and the codebook subset restriction\n",
            N_ports,
            cfg->ri_restriction);
      return false;
    }
  } else {
    // RI not reported: rank 1
    const uint8_t ri_restriction = cfg->measurement_bitmap & (1 << 1) ? cfg->ri_restriction : 1;
    if (!nr_csi_ri_port_selection(ports, nb_antennas_rx, ri_restriction, &R[0][0], num_re, noise, &rank, &sinr_dB)) {
      LOG_W(NR_PHY, "RI: no rank of %d ports allowed by RI restriction 0x%02x\n", N_ports, ri_restriction);
      return false;
    }
  }
  *rank_indicator = rank - 1;
  *precoded_sinr_dB = sinr_dB;
  return true;
}

static bool nr_csi_im_power_estimation(const PHY_VARS_NR_UE *ue,
                                       const fapi_nr_dl_config_csiim_pdu_rel15_t *csiim_config_pdu,
                                       uint32_t *interference_plus_noise_power,
                                       const c16_t rxdataF[][ue->frame_parms.samples_per_slot_wCP])
{
  const NR_DL_FRAME_PARMS *frame_parms = &ue->frame_parms;

  // startingRB is relative to CRB0 (TS 38.331 section 6.3.2, CSI-FrequencyOccupation).
  const int bwp_end = csiim_config_pdu->bwp_start + csiim_config_pdu->bwp_size;
  const int end_rb = min(csiim_config_pdu->start_rb + csiim_config_pdu->nr_of_rbs, bwp_end);

  int32_t count = 0;
  // Accumulated squared int16_t samples can exceed INT32_MAX within one CSI-IM resource.
  int64_t sum_re = 0;
  int64_t sum_im = 0;
  int64_t sum2_re = 0;
  int64_t sum2_im = 0;

  int l_csiim[4] = {-1, -1, -1, -1};

  for(int symb_idx = 0; symb_idx < 4; symb_idx++) {

    uint8_t symb = csiim_config_pdu->l_csiim[symb_idx];
    bool done = false;
    for (int symb_idx2 = 0; symb_idx2 < symb_idx; symb_idx2++) {
      if (l_csiim[symb_idx2] == symb) {
        done = true;
      }
    }

    if (done) {
      continue;
    }

    l_csiim[symb_idx] = symb;
    uint64_t symbol_offset = symb*frame_parms->ofdm_symbol_size;

    for (int ant_rx = 0; ant_rx < frame_parms->nb_antennas_rx; ant_rx++) {

      const c16_t *rx_signal = &rxdataF[ant_rx][symbol_offset];

      const int dc_sc = frame_parms->N_RB_DL * NR_NB_SC_PER_RB / 2;
      for (int rb = csiim_config_pdu->start_rb; rb < end_rb; rb++) {
        const uint sc0_offset = rb * NR_NB_SC_PER_RB;

        for (int sc_idx = 0; sc_idx < 4; sc_idx++) {
          int sc = sc0_offset + csiim_config_pdu->k_csiim[sc_idx];
#ifdef NR_CSIIM_DEBUG
          LOG_I(NR_PHY, "(ant_rx %i, sc %i) real %i, imag %i\n", ant_rx, sc, rx_signal[sc].r, rx_signal[sc].i);
#endif

          if (sc == dc_sc) // skip DC for noise power estimation
            continue;
          sum_re += rx_signal[sc].r;
          sum_im += rx_signal[sc].i;
          sum2_re += rx_signal[sc].r * rx_signal[sc].r;
          sum2_im += rx_signal[sc].i * rx_signal[sc].i;
          count++;
        }
      }
    }
  }

  if (count == 0)
    return false;

  int64_t power_re = sum2_re / count - (sum_re / count) * (sum_re / count);
  int64_t power_im = sum2_im / count - (sum_im / count) * (sum_im / count);

  *interference_plus_noise_power = power_re + power_im;

#ifdef NR_CSIIM_DEBUG
  LOG_I(NR_PHY, "interference_plus_noise_power based on CSI-IM = %i\n", *interference_plus_noise_power);
#endif
  return true;
}

static double get_cfo(const double phase_diff, const int sym0, const int sym1, const NR_DL_FRAME_PARMS *fp)
{
  const double one_fs = 1.0 / (fp->samples_per_frame * 100);
  int sample_count = 0;
  for (int s = sym0 + 1; s <= sym1; s++) {
    const int prefix = (s % (7 * (1 << fp->numerology_index))) ? fp->nb_prefix_samples : fp->nb_prefix_samples0;
    sample_count += (fp->ofdm_symbol_size + prefix);
  }
  const double delta_time = sample_count * one_fs;
  const double cfo = phase_diff / (2 * M_PI * delta_time);
  return cfo;
}

static void nr_ue_trs_processing(PHY_VARS_NR_UE *ue,
                                 const c16_t res0_est[][1][ue->frame_parms.ofdm_symbol_size],
                                 const c16_t res1_est[][1][ue->frame_parms.ofdm_symbol_size],
                                 const c16_t freq_interp_est[][1][ue->frame_parms.ofdm_symbol_size],
                                 const fapi_nr_dl_config_csirs_pdu_rel15_t *csirs_config_pdu,
                                 const csi_mapping_parms_t *csi_mapping,
                                 const int sym0,
                                 const int sym1,
                                 int *cfo,
                                 int *time_offset)
{
  AssertFatal((sym0 > -1) && (sym1 > -1) && (sym1 > sym0), "Invalid symbol index for TRS estimation\n");
  const NR_DL_FRAME_PARMS *fp = &ue->frame_parms;
  // CFO estimation
  const int ant_rx = 0; // Estimate only on first antenna port
  cd_t phase_diff = {0.0};
  AssertFatal(csirs_config_pdu->freq_density == 3,
              "CSI-RS for tracking must have freq density of 3 but has %d\n",
              csirs_config_pdu->freq_density);
  AssertFatal(csi_mapping->kprime == 0 && csi_mapping->lprime == 0, "Invalid kprime, lprime for CSI-RS for tracking (row 1)\n");
  for (int rb = csirs_config_pdu->start_rb; rb < (csirs_config_pdu->start_rb + csirs_config_pdu->nr_of_rbs); rb++) {
    for (int cdm_id = 0; cdm_id < csi_mapping->size; cdm_id++) {
      uint16_t kinit = rb * NR_NB_SC_PER_RB;
      uint16_t k = kinit + csi_mapping->koverline[cdm_id];

      const c16_t *res0 = res0_est[ant_rx][0];
      const c16_t *res1 = res1_est[ant_rx][0];
      phase_diff.r += res1[k].r * res0[k].r + res1[k].i * res0[k].i;
      phase_diff.i += res1[k].i * res0[k].r - res1[k].r * res0[k].i;
    }
  }
  *cfo = (int)get_cfo(atan2(phase_diff.i, phase_diff.r), sym0, sym1, fp);

  if (time_offset) {
    // Time offset estimation
    __attribute__((aligned(32))) c16_t time_est[fp->ofdm_symbol_size];
    delay_t delay = {0};
    nr_est_delay(fp->ofdm_symbol_size, freq_interp_est[ant_rx][0], time_est, &delay);
    *time_offset = delay.delay_max_pos;
  }
}

void nr_ue_csi_im_procedures(PHY_VARS_NR_UE *ue,
                             const c16_t rxdataF[][ue->frame_parms.samples_per_slot_wCP],
                             const fapi_nr_dl_config_csiim_pdu_rel15_t *csiim_config_pdu)
{

#ifdef NR_CSIIM_DEBUG
  LOG_I(NR_PHY, "csiim_config_pdu->bwp_size = %i\n", csiim_config_pdu->bwp_size);
  LOG_I(NR_PHY, "csiim_config_pdu->bwp_start = %i\n", csiim_config_pdu->bwp_start);
  LOG_I(NR_PHY, "csiim_config_pdu->subcarrier_spacing = %i\n", csiim_config_pdu->subcarrier_spacing);
  LOG_I(NR_PHY, "csiim_config_pdu->start_rb = %i\n", csiim_config_pdu->start_rb);
  LOG_I(NR_PHY, "csiim_config_pdu->nr_of_rbs = %i\n", csiim_config_pdu->nr_of_rbs);
  LOG_I(NR_PHY, "csiim_config_pdu->k_csiim = %i.%i.%i.%i\n", csiim_config_pdu->k_csiim[0], csiim_config_pdu->k_csiim[1], csiim_config_pdu->k_csiim[2], csiim_config_pdu->k_csiim[3]);
  LOG_I(NR_PHY, "csiim_config_pdu->l_csiim = %i.%i.%i.%i\n", csiim_config_pdu->l_csiim[0], csiim_config_pdu->l_csiim[1], csiim_config_pdu->l_csiim[2], csiim_config_pdu->l_csiim[3]);
#endif

  ue->nr_csi_info->csi_im_meas_computed =
      nr_csi_im_power_estimation(ue, csiim_config_pdu, &ue->nr_csi_info->interference_plus_noise_power, rxdataF);
}

void nr_ue_csi_rs_procedures(PHY_VARS_NR_UE *ue,
                             const UE_nr_rxtx_proc_t *proc,
                             const c16_t rxdataF[][ue->frame_parms.samples_per_slot_wCP],
                             fapi_nr_dl_config_csirs_pdu_rel15_t *csirs_config_pdu,
                             c16_t trs_estimates[][1][ue->frame_parms.ofdm_symbol_size],
                             const int res_idx,
                             const int trs_sym0)
{

#ifdef NR_CSIRS_DEBUG
  LOG_I(NR_PHY, "csirs_config_pdu->subcarrier_spacing = %i\n", csirs_config_pdu->subcarrier_spacing);
  LOG_I(NR_PHY, "csirs_config_pdu->cyclic_prefix = %i\n", csirs_config_pdu->cyclic_prefix);
  LOG_I(NR_PHY, "csirs_config_pdu->start_rb = %i\n", csirs_config_pdu->start_rb);
  LOG_I(NR_PHY, "csirs_config_pdu->nr_of_rbs = %i\n", csirs_config_pdu->nr_of_rbs);
  LOG_I(NR_PHY, "csirs_config_pdu->csi_type = %i (0:TRS, 1:CSI-RS NZP, 2:CSI-RS ZP)\n", csirs_config_pdu->csi_type);
  LOG_I(NR_PHY, "csirs_config_pdu->row = %i\n", csirs_config_pdu->row);
  LOG_I(NR_PHY, "csirs_config_pdu->freq_domain = %i\n", csirs_config_pdu->freq_domain);
  LOG_I(NR_PHY, "csirs_config_pdu->symb_l0 = %i\n", csirs_config_pdu->symb_l0);
  LOG_I(NR_PHY, "csirs_config_pdu->symb_l1 = %i\n", csirs_config_pdu->symb_l1);
  LOG_I(NR_PHY, "csirs_config_pdu->cdm_type = %i\n", csirs_config_pdu->cdm_type);
  LOG_I(NR_PHY, "csirs_config_pdu->freq_density = %i (0: dot5 (even RB), 1: dot5 (odd RB), 2: one, 3: three)\n", csirs_config_pdu->freq_density);
  LOG_I(NR_PHY, "csirs_config_pdu->scramb_id = %i\n", csirs_config_pdu->scramb_id);
  LOG_I(NR_PHY, "csirs_config_pdu->power_control_offset = %i\n", csirs_config_pdu->power_control_offset);
  LOG_I(NR_PHY, "csirs_config_pdu->power_control_offset_ss = %i\n", csirs_config_pdu->power_control_offset_ss);
#endif

  if(csirs_config_pdu->csi_type == 2) {
    LOG_E(NR_PHY, "Handling of ZP CSI-RS not handled yet at PHY\n");
    return;
  }

  const NR_DL_FRAME_PARMS *frame_parms = &ue->frame_parms;
  csi_mapping_parms_t mapping_parms = get_csi_mapping_parms(csirs_config_pdu->row,
                                                            csirs_config_pdu->freq_domain,
                                                            csirs_config_pdu->symb_l0,
                                                            csirs_config_pdu->symb_l1);
  nr_csi_info_t *csi_info = ue->nr_csi_info;
  nr_generate_csi_rs(frame_parms,
                     &mapping_parms,
                     AMP,
                     proc->nr_slot_rx,
                     csirs_config_pdu->freq_density,
                     csirs_config_pdu->start_rb,
                     csirs_config_pdu->nr_of_rbs,
                     csirs_config_pdu->symb_l0,
                     csirs_config_pdu->symb_l1,
                     csirs_config_pdu->row,
                     csirs_config_pdu->scramb_id,
                     csirs_config_pdu->power_control_offset_ss,
                     csirs_config_pdu->cdm_type,
                     csi_info->csi_rs_generated_signal,
                     0);

  csi_info->csi_rs_generated_signal_bits = log2_approx(AMP);

  /* OFDM symbol size \times sizeof(c16_t) is always multiple of 64. Since the
  estimates have first RB at start of buffer we don't need padding for 32 or 64
  byte alignment. */
  c16_t csi_rs_ls_estimated_channel[frame_parms->nb_antennas_rx][mapping_parms.ports][frame_parms->ofdm_symbol_size];
  c16_t csi_rs_estimated_channel_freq[frame_parms->nb_antennas_rx][mapping_parms.ports][frame_parms->ofdm_symbol_size];

  int CDM_group_size = get_cdm_group_size(csirs_config_pdu->cdm_type);
  c16_t csi_rs_received_signal[frame_parms->nb_antennas_rx][frame_parms->samples_per_slot_wCP];
  uint32_t rsrp = 0;
  int rsrp_dBm = 0;
  uint32_t noise_power = 0;
  nr_get_csi_rs_signal(ue,
                       proc,
                       csirs_config_pdu,
                       csi_info,
                       &mapping_parms,
                       CDM_group_size,
                       csi_rs_received_signal,
                       &rsrp,
                       &rsrp_dBm,
                       &noise_power,
                       rxdataF);

  // if we need to measure only RSRP no need to do channel estimation
  if (csirs_config_pdu->measurement_bitmap != 1) {
    const bool use_trs_buff = (csirs_config_pdu->csi_type == 0 && res_idx == 0);
    nr_csi_rs_channel_estimation(frame_parms,
                                 csirs_config_pdu,
                                 csi_info,
                                 (const c16_t **)csi_info->csi_rs_generated_signal,
                                 csi_rs_received_signal,
                                 &mapping_parms,
                                 CDM_group_size,
                                 (use_trs_buff) ? trs_estimates : csi_rs_ls_estimated_channel,
                                 csi_rs_estimated_channel_freq);
  }

  const uint32_t noise = csi_info->csi_im_meas_computed ? csi_info->interference_plus_noise_power : noise_power;
  uint8_t rank_indicator = 0;
  nr_csi_pmi_t pmi = {0};
  int32_t precoded_sinr_dB = 0;
  bool sinr_valid = false;
  // bitmap bit 1 RI, bit 3 PMI, bit 4 CQI
  if (csirs_config_pdu->measurement_bitmap & ((1 << 1) | (1 << 3) | (1 << 4))) {
    sinr_valid = nr_csi_rs_ri_pmi_sinr(frame_parms->nb_antennas_rx,
                                       mapping_parms.ports,
                                       frame_parms->ofdm_symbol_size,
                                       csi_rs_estimated_channel_freq,
                                       csirs_config_pdu,
                                       (mapping_parms.kprime + 1) * (mapping_parms.lprime + 1),
                                       noise > 0 ? noise : 1,
                                       &rank_indicator,
                                       &pmi,
                                       &precoded_sinr_dB);
    if (!sinr_valid)
      rank_indicator = nr_csi_restrict_rank(1, csirs_config_pdu->ri_restriction) - 1;
  }
  // CQI 0 (out of range) without a valid rank
  const uint8_t cqi = sinr_valid && (csirs_config_pdu->measurement_bitmap & 16) ? nr_csi_cqi_from_sinr(precoded_sinr_dB) : 0;

  int trs_cfo = 0;
  const bool do_trs_est = (csirs_config_pdu->csi_type == 0) && (res_idx == 1);
  if (do_trs_est) {
    start_meas_nr_ue_phy(ue, TRS_PROCESSING);
    nr_ue_trs_processing(ue,
                         trs_estimates,
                         csi_rs_ls_estimated_channel,
                         csi_rs_estimated_channel_freq,
                         csirs_config_pdu,
                         &mapping_parms,
                         trs_sym0,
                         csirs_config_pdu->symb_l0,
                         &trs_cfo,
                         NULL); // Time offset not estimated because it is corrected using PBCH DMRS
    stop_meas_nr_ue_phy(ue, TRS_PROCESSING);
  }

  switch (csirs_config_pdu->measurement_bitmap) {
    case 0:
      if (do_trs_est)
        LOG_D(NR_PHY, "%d.%d TRS estimated CFO: %d Hz\n", proc->frame_rx, proc->nr_slot_rx, trs_cfo);
      break;
    case 1:
      LOG_D(NR_PHY, "%d.%d [UE %d] RSRP = %i dBm\n", proc->frame_rx, proc->nr_slot_rx, ue->Mod_id, rsrp_dBm);
      break;
    case 18:
      LOG_D(NR_PHY, "RI = %i, SINR = %i dB, CQI = %i\n", rank_indicator + 1, precoded_sinr_dB, cqi);
      break;
    case 19:
      LOG_D(NR_PHY, "RSRP = %i dBm, RI = %i, SINR = %i dB, CQI = %i\n", rsrp_dBm, rank_indicator + 1, precoded_sinr_dB, cqi);
      break;
    case 26 :
      LOG_D(NR_PHY, "RI = %i i1 = %i.%i.%i, i2 = %i, SINR = %i dB, CQI = %i\n",
            rank_indicator + 1, pmi.i_1_1, pmi.i_1_2, pmi.i_1_3, pmi.i_2, precoded_sinr_dB, cqi);
      break;
    case 27 :
      LOG_D(NR_PHY, "RSRP = %i dBm, RI = %i i1 = %i.%i.%i, i2 = %i, SINR = %i dB, CQI = %i\n",
            rsrp_dBm, rank_indicator + 1, pmi.i_1_1, pmi.i_1_2, pmi.i_1_3, pmi.i_2, precoded_sinr_dB, cqi);
      break;
    default :
      AssertFatal(false, "Not supported measurement configuration\n");
  }

  if (!ue->cont_fo_comp && do_trs_est && csirs_config_pdu->last_trs_slot) {
    trs_freq_correction(ue, trs_cfo);
  }

  // Send CSI measurements to MAC
  if (!ue->if_inst || !ue->if_inst->dl_indication)
    return;

  // Do not send TRS measurements to MAC
  if (csirs_config_pdu->measurement_bitmap == 0) {
    return;
  }

  fapi_nr_l1_measurements_t l1_measurements = {
      .gNB_index = proc->gNB_id,
      .meas_type = NFAPI_NR_CSI_MEAS,
      .Nid_cell = frame_parms->Nid_cell,
      .is_neighboring_cell = false,
      .rsrp_dBm = rsrp_dBm,
      .rank_indicator = rank_indicator,
      .i_1_1 = pmi.i_1_1,
      .i_1_2 = pmi.i_1_2,
      .i_1_3 = pmi.i_1_3,
      .i_2 = pmi.i_2,
      .cqi = cqi,
      .radiolink_monitoring = RLM_no_monitoring, // TODO do be activated in case of RLM based on CSI-RS
  };
  fapi_nr_rx_indication_t rx_ind;
  rx_ind.number_pdus = 0;
  nr_fill_rx_indication(&rx_ind, FAPI_NR_MEAS_IND, ue, 0, 0, NULL, proc, (void *)&l1_measurements);
  nr_downlink_indication_t dl_indication = (nr_downlink_indication_t){
      .gNB_index = proc->gNB_id,
      .module_id = ue->Mod_id,
      .cc_id = ue->CC_id,
      .hfn = proc->hfn_rx,
      .frame = proc->frame_rx,
      .slot = proc->nr_slot_rx,
      .rx_ind = &rx_ind,
  };
  ue->if_inst->dl_indication(&dl_indication);
}
