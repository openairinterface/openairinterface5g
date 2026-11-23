/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include "PHY/phy_extern.h"
#include "PHY/impl_defs_top.h"
#include "PHY/nr_phy_common/inc/nr_sch_dmrs.h"
#include "PHY/NR_UE_TRANSPORT/nr_transport_proto_ue.h"
#include "PHY/NR_REFSIG/dmrs_nr.h"
#include "PHY/NR_REFSIG/ptrs_nr.h"
#include "PHY/NR_ESTIMATION/nr_ul_estimation.h"
#include "PHY/defs_nr_common.h"
#include "common/utils/nr/nr_common.h"
#include "PHY/NR_REFSIG/sl_refsig_defs.h"
#include "executables/nr-uesoftmodem.h"
#include "PHY/nr_phy_common/inc/nr_phy_common.h"
#include "SCHED_NR_UE/defs.h"
#include "PHY/nr_phy_common/inc/nr_channel_compensation.h"
#include "PHY/nr_phy_common/inc/nr_compute_llr.h"
#include "openair1/PHY/MODULATION/modulation_UE.h"
#include "PHY/sse_intrin.h"

#define INVALID_VALUE 255

void nr_pssch_extract_rbs(int rxFSz,
                          c16_t rxdataF[][rxFSz],
			  int rxdataFextSz,
			  c16_t rxdataF_ext[][rxdataFextSz],
			  c16_t chF_ext[][rxdataFextSz],
                          NR_gNB_PUSCH *pusch_vars,
                          int slot,
                          unsigned char symbol,
			  uint32_t dmrs_symbol,
                          uint8_t is_dmrs_symbol,
                          uint32_t bwp_start,
                          uint32_t rb_start,
                          uint32_t rb_size,
                          uint32_t nrOfLayers,
                          uint32_t num_dmrs_cdm_grps_no_data,
                          uint32_t dmrs_config_type,
                          NR_DL_FRAME_PARMS *frame_parms) {
 
  unsigned short start_re, re, nb_re_pusch;
  unsigned char aarx, aatx;
  uint32_t rxF_ext_index = 0;
  uint32_t ul_ch0_ext_index = 0;
  uint32_t ul_ch0_index = 0;
  c16_t *rxF,*rxF_ext;
  c16_t *ul_ch0,*ul_ch0_ext;
  int soffset = 0; /*(slot&3)*frame_parms->symbols_per_slot*frame_parms->ofdm_symbol_size;*/

#ifdef DEBUG_RB_EXT
  printf("--------------------symbol = %d-----------------------\n", symbol);
  printf("--------------------ch_ext_index = %d-----------------------\n", symbol*NR_NB_SC_PER_RB * rb_size);
#endif

  uint8_t is_data_re;
  // rxdataF is FFT shifted by nr_slot_fep(): the REs of the carrier are contiguous
  // from index 0, so the RE index is the subcarrier number itself.
  start_re = ((rb_start + bwp_start) * NR_NB_SC_PER_RB) % frame_parms->ofdm_symbol_size;
  nb_re_pusch = NR_NB_SC_PER_RB * rb_size;

  for (aarx = 0; aarx < frame_parms->nb_antennas_rx; aarx++) {

    rxF = &rxdataF[aarx][soffset+(symbol * frame_parms->ofdm_symbol_size)];
    // rxFext/chFext are per-symbol scratch buffers (indexed from 0), matching
    // the channel compensation which reads them from offset 0.
    rxF_ext = &rxdataF_ext[aarx][0];
    AssertFatal(soffset + (symbol * frame_parms->ofdm_symbol_size) + start_re < rxFSz, "rxF offset is greater than the buffer size\n");
    LOG_D(NR_PHY,"symbol %d : rxF energy %d\n",symbol,dB_fixed(signal_energy_nodc(rxF,frame_parms->ofdm_symbol_size)));
    if (is_dmrs_symbol == 0) {
      if (start_re + nb_re_pusch <= frame_parms->ofdm_symbol_size) {
        memcpy((void*)rxF_ext, (void*)&rxF[start_re], nb_re_pusch*sizeof(c16_t));
      } else {
        int neg_length = frame_parms->ofdm_symbol_size-start_re;
        int pos_length = nb_re_pusch-neg_length;
        memcpy((void*)rxF_ext, (void*)&rxF[start_re], neg_length*sizeof(c16_t));
        memcpy((void*)&rxF_ext[neg_length], (void*)rxF, pos_length*sizeof(c16_t));
      }

      for (aatx = 0; aatx < nrOfLayers; aatx++) {
        ul_ch0 = (c16_t*)&pusch_vars->ul_ch_estimates[aatx*frame_parms->nb_antennas_rx + aarx][dmrs_symbol*frame_parms->ofdm_symbol_size]; // update channel estimates if new dmrs symbol are available
        ul_ch0_ext = &chF_ext[aatx*frame_parms->nb_antennas_rx + aarx][0];
        memcpy((void*)ul_ch0_ext, (void*)ul_ch0,nb_re_pusch*sizeof(c16_t));
      }
    } else {

      for (aatx = 0; aatx < nrOfLayers; aatx++) {
        ul_ch0 = (c16_t*)&pusch_vars->ul_ch_estimates[aatx*frame_parms->nb_antennas_rx + aarx][dmrs_symbol*frame_parms->ofdm_symbol_size]; // update channel estimates if new dmrs symbol are available
        ul_ch0_ext = &chF_ext[aatx*frame_parms->nb_antennas_rx + aarx][0];

        rxF_ext_index = 0;
        ul_ch0_ext_index = 0;
        ul_ch0_index = 0;
        for (re = 0; re < nb_re_pusch; re++) {
          uint16_t k = start_re + re;
          is_data_re = allowed_xlsch_re_in_dmrs_symbol(k, start_re, frame_parms->ofdm_symbol_size, num_dmrs_cdm_grps_no_data, dmrs_config_type);

          // save only data and respective channel estimates
          if (is_data_re == 1) {
            if (aatx == 0) {
              rxF_ext[rxF_ext_index] = rxF[(start_re + re) % frame_parms->ofdm_symbol_size];
              rxF_ext_index++;
            }

            ul_ch0_ext[ul_ch0_ext_index] = ul_ch0[ul_ch0_index];
            ul_ch0_ext_index++;
          }
          ul_ch0_index++;
        }
      }
    }
  }
}

void nr_slsch_scale_channel(int buffer_length,
	           	    c16_t sl_ch_estimates_ext[][buffer_length],
                            NR_DL_FRAME_PARMS *frame_parms,
                            uint8_t symbol,
                            uint8_t is_dmrs_symbol,
			    uint32_t nrOfLayers,
                            uint32_t len,
                            unsigned short nb_rb,
                            int shift_ch_ext)
{

  // Determine scaling amplitude based the symbol
  int b = 3;
  short ch_amp = 1024 * 8;
  if (shift_ch_ext > 3) {
    b = 0;
    ch_amp >>= (shift_ch_ext - 3);
    if (ch_amp == 0) {
      ch_amp = 1;
    }
  } else {
    b -= shift_ch_ext;
  }
  simde__m128i ch_amp128 = simde_mm_set1_epi16(ch_amp); // Q3.13
  const simde__m128i b128 = simde_mm_cvtsi32_si128(b);
  LOG_D(PHY, "Scaling PUSCH Chest in OFDM symbol %d by %d, pilots %d nb_rb %d NCP %d symbol %d\n", symbol, ch_amp, is_dmrs_symbol, nb_rb, frame_parms->Ncp, symbol);

  uint32_t nb_rb_0 = len / 12 + ((len % 12) ? 1 : 0);
  for (int aatx = 0; aatx < nrOfLayers; aatx++) {
    for (int aarx = 0; aarx < frame_parms->nb_antennas_rx; aarx++) {
      simde__m128i *sl_ch128 = (simde__m128i *)&sl_ch_estimates_ext[aatx * frame_parms->nb_antennas_rx + aarx][0]; // per-symbol scratch
      for (int rb = 0; rb < nb_rb_0; rb++) {
        sl_ch128[0] = simde_mm_mulhi_epi16(sl_ch128[0], ch_amp128);
        sl_ch128[0] = simde_mm_sll_epi16(sl_ch128[0], b128);

        sl_ch128[1] = simde_mm_mulhi_epi16(sl_ch128[1], ch_amp128);
        sl_ch128[1] = simde_mm_sll_epi16(sl_ch128[1], b128);

        sl_ch128[2] = simde_mm_mulhi_epi16(sl_ch128[2], ch_amp128);
        sl_ch128[2] = simde_mm_sll_epi16(sl_ch128[2], b128);
        sl_ch128 += 3;
      }
    }
  }
}

//compute average channel_level on each (TX,RX) antenna pair
void nr_slsch_channel_level(int buffer_length,
		            c16_t sl_ch_estimates_ext[][buffer_length],
                            NR_DL_FRAME_PARMS *frame_parms,
                            int32_t *avg,
                            uint8_t symbol,
                            uint32_t len,
                            uint32_t nrOfLayers,
                            unsigned short nb_rb)
{

  short rb;
  unsigned char aatx, aarx;
  simde__m128i *sl_ch128, avg128U;

  int16_t x = factor2(len);
  int16_t y = (len)>>x;

  uint32_t nb_rb_0 = len/12 + ((len%12)?1:0);

  for (aatx = 0; aatx < nrOfLayers; aatx++) {
    for (aarx = 0; aarx < frame_parms->nb_antennas_rx; aarx++) {
      //clear average level
      avg128U = simde_mm_setzero_si128();

      sl_ch128=(simde__m128i *)&sl_ch_estimates_ext[aatx*frame_parms->nb_antennas_rx+aarx][0]; // per-symbol scratch

      for (rb = 0; rb < nb_rb_0; rb++) {
        avg128U = simde_mm_add_epi32(avg128U, simde_mm_srai_epi32(simde_mm_madd_epi16(sl_ch128[0], sl_ch128[0]), x));
        avg128U = simde_mm_add_epi32(avg128U, simde_mm_srai_epi32(simde_mm_madd_epi16(sl_ch128[1], sl_ch128[1]), x));
        avg128U = simde_mm_add_epi32(avg128U, simde_mm_srai_epi32(simde_mm_madd_epi16(sl_ch128[2], sl_ch128[2]), x));
        sl_ch128+=3;
      }

      avg[aatx*frame_parms->nb_antennas_rx+aarx] = (((int32_t*)&avg128U)[0] +
                                                    ((int32_t*)&avg128U)[1] +
                                                    ((int32_t*)&avg128U)[2] +
                                                    ((int32_t*)&avg128U)[3]) / y;
    }
  }
}

//==============================================================================================
extern int dmrs_pscch_mask[2];
/* Main Function */
void nr_rx_pssch(PHY_VARS_NR_UE *ue,
                 const UE_nr_rxtx_proc_t *proc,
                 nr_phy_data_t *phy_data,
                 int rxFSz,
                 c16_t rxdataF[][rxFSz],
		 int16_t *llrs,
                 uint8_t pssch_id,
                 uint32_t frame,
                 uint8_t slot,
                 unsigned char harq_pid)
{

  uint8_t aarx, aatx;
  uint32_t nb_re_pusch, bwp_start_subcarrier;
  int avgs = 0;

  NR_DL_FRAME_PARMS *frame_parms = &ue->SL_UE_PHY_PARAMS.sl_frame_params;
  sl_nr_rx_config_pssch_sci_pdu_t *pssch_pdu = &phy_data->nr_sl_pssch_sci_pdu;
  uint32_t nrOfLayers = pssch_pdu->num_layers;
  uint32_t rb_start = pssch_pdu->startrb;
  uint32_t bwp_start = 0;
  uint32_t rnti = 0;

  // num_subch is the resource-pool width; l_subch is the SCI-signalled grant.
  uint32_t rb_size = pssch_pdu->l_subch * pssch_pdu->subchannel_size;
  uint32_t qam_mod_order             = pssch_pdu->mod_order;
  uint32_t start_symbol_index        = 1;
  uint32_t nr_of_symbols             = pssch_pdu->pssch_numsym;
  uint32_t dmrs_config_type          = 0;
  uint32_t num_dmrs_cdm_grps_no_data = 1;
  uint32_t ul_dmrs_symb_pos          = pssch_pdu->dmrs_symbol_position;
  uint32_t dmrs_ports                = pssch_pdu->num_layers;
  int sci1_re_per_symb = pssch_pdu->pscch_numrbs*NR_NB_SC_PER_RB; 
  int sci2_re = get_NREsci2(pssch_pdu->sci2_alpha_times_100,
                            pssch_pdu->sci2_len,
                            pssch_pdu->sci2_beta_offset,
                            pssch_pdu->pssch_numsym,
                            pssch_pdu->pscch_numsym,
                            pssch_pdu->pscch_numrbs,
                            pssch_pdu->l_subch,
                            pssch_pdu->subchannel_size,
                            pssch_pdu->targetCodeRate);

  int16_t sci2_llrs[(sci2_re*2)] __attribute__((aligned(16)));
  int16_t unscrambled_sci2_llrs[(sci2_re*3)] __attribute__((aligned(16)));
  uint8_t number_dmrs_symbols = 0;
  uint16_t start_symbol = 1;
  for (int l = start_symbol; l < start_symbol + nr_of_symbols; l++)
    number_dmrs_symbols += ((pssch_pdu->dmrs_symbol_position)>>l)&0x01;

  const uint8_t nb_re_dmrs = get_num_dmrs_re_per_rb(pusch_dmrs_type1, 1);

  int sci1_dmrs_overlap = pssch_pdu->dmrs_symbol_position & dmrs_pscch_mask[pssch_pdu->pscch_numsym-2];

  int sci2_cnt=0;
  int sci2_left = sci2_re;
  int num_CSI_REs = 0;
  uint16_t sci1_re = pssch_pdu->pscch_numsym * pssch_pdu->pscch_numrbs * NR_NB_SC_PER_RB;

  uint32_t G = nr_get_G_SL(rb_size,
                           nr_of_symbols,
                           nb_re_dmrs,
                           number_dmrs_symbols, // number of dmrs symbols irrespective of single or double symbol dmrs
                           sci1_dmrs_overlap,
                           sci1_re,
                           pssch_pdu->pscch_numrbs,
                           sci2_re,
                           num_CSI_REs,
                           pssch_pdu->mod_order,
                           pssch_pdu->num_layers);

  int avg[frame_parms->nb_antennas_rx*nrOfLayers];
  NR_gNB_PUSCH *pusch_vars = &ue->pssch_vars[pssch_id];
  int dmrs_symbol = INVALID_VALUE;
  int cl_done = 0;

  // rxdataF is FFT shifted by nr_slot_fep(), see nr_pssch_extract_rbs()
  bwp_start_subcarrier = ((rb_start + bwp_start) * NR_NB_SC_PER_RB) % frame_parms->ofdm_symbol_size;
  LOG_D(PHY, "pusch %d.%d : bwp_start_subcarrier %d, rb_start %d\n", frame, slot, bwp_start_subcarrier, rb_start);
  LOG_D(PHY,"pusch %d.%d : ul_dmrs_symb_pos %x\n",frame,slot,ul_dmrs_symb_pos);
  LOG_D(PHY,"ulsch RX %x : start_rb %d nb_rb %d Nl %d Tpmi %d bwp_start %d start_sc %d start_symbol %d num_symbols %d cdmgrpsnodata %d num_dmrs %d dmrs_ports %d\n",
          rnti,rb_start,rb_size,
          nrOfLayers,0,bwp_start,0,start_symbol_index,nr_of_symbols,
          num_dmrs_cdm_grps_no_data,ul_dmrs_symb_pos,dmrs_ports);
  //----------------------------------------------------------
  //--------------------- Channel estimation ---------------------
  //----------------------------------------------------------
  int max_ch = 0;
  uint32_t nvar = 0;
  for(uint8_t symbol = start_symbol_index; symbol < (start_symbol_index + nr_of_symbols); symbol++) {
    uint8_t dmrs_symbol_flag = (ul_dmrs_symb_pos >> symbol) & 0x01;
    LOG_D(PHY, "symbol %d, dmrs_symbol_flag :%d\n", symbol, dmrs_symbol_flag);
    
    if (dmrs_symbol_flag == 1) {
      if (dmrs_symbol == INVALID_VALUE)
        dmrs_symbol = symbol;

      uint32_t nvar_symbol = 0;
      for (int nl=0; nl<nrOfLayers; nl++) {
        uint32_t nvar_tmp = 0;
	int dmrs_port = get_dmrs_port(nl,dmrs_ports);
	if (dmrs_port<0) return;
        nr_pssch_channel_estimation(ue,rxFSz,rxdataF,
                                    slot,
                                    dmrs_port,
                                    symbol,
                                    pssch_id,
                                    bwp_start_subcarrier,
                                    pssch_pdu,
                                    &max_ch,
                                    &nvar_tmp);
        nvar += nvar_tmp;
        nvar_symbol += nvar_tmp;
      }
      (void) nvar; // prevent warning

      /*
       * PSSCH signal / noise power measurement, consumed by the DTX (energy)
       * detection in phy_procedures_nrUE_SL. Sidelink measurements are not
       * allocated for the SL UE, so instead of gNB_I0_measurements() we derive
       * the signal power from the channel estimates and the noise power from
       * the channel-estimation residual (nvar). Values are accumulated over the
       * DMRS symbols; the consumer divides by the number of DMRS symbols.
       */
      for (aarx = 0; aarx < frame_parms->nb_antennas_rx; aarx++) {
        if (symbol == dmrs_symbol) {
          pusch_vars->ulsch_power[aarx] = 0;
          pusch_vars->ulsch_noise_power[aarx] = 0;
        }
        for (aatx = 0; aatx < nrOfLayers; aatx++) {
          pusch_vars->ulsch_power[aarx] += signal_energy_nodc(
              (c16_t *)&pusch_vars->ul_ch_estimates[aatx * frame_parms->nb_antennas_rx + aarx][symbol * frame_parms->ofdm_symbol_size],
              rb_size * NR_NB_SC_PER_RB);
        }
        pusch_vars->ulsch_noise_power[aarx] += nvar_symbol / nrOfLayers;
        LOG_D(NR_PHY,
              "aa %d, symbol %d, rb_start %d, rb_size %d: ulsch_power %d, ulsch_noise_power %d\n",
              aarx, symbol, rb_start, rb_size,
              pusch_vars->ulsch_power[aarx],
              pusch_vars->ulsch_noise_power[aarx]);
      }
    }
  }

  nvar /= (nr_of_symbols * nrOfLayers * frame_parms->nb_antennas_rx);
  int off = ((rb_size&1) == 1)? 4:0;
  uint32_t rxdataF_ext_offset = 0;
  uint8_t shift_ch_ext = nrOfLayers > 1 ? log2_approx(max_ch >> 11) : 0;

  // Flag to select the receiver: (true) Nonlinear ML receiver, (false) Linear MMSE receiver
  // By default, we are using the Nonlinear ML receiver, except
  //  - for 256QAM as Nonlinear ML receiver is not implemented for 256QAM
  //  - for 64QAM as Nonlinear ML receiver requires more processing time than MMSE, and many machines are not powerful enough
  bool ml_rx = true;
  if (nrOfLayers != 2 || qam_mod_order >= 6) {
    ml_rx = false;
  }

  int ad_shift = 0;
  if (nrOfLayers == 1) {
    ad_shift = 1 + log2_approx(frame_parms->nb_antennas_rx >> 2);
  } else if (ml_rx == false) {
    ad_shift = -3; // For 2-layers, we are already doing a bit shift in the nr_ulsch_mmse_2layers() function, so we can use more bits
  }
  // Must match the per-symbol stride used for rxdataF_comp downstream
  // (symbol*(off+rb_size*12)) so channel compensation writes and the LLR
  // computation reads the same locations.
  int ext_buffer_length = off + rb_size * NR_NB_SC_PER_RB;
  c16_t data_symbols[ext_buffer_length] __attribute__((aligned(32)));
  c16_t data_maga[ext_buffer_length] __attribute__((aligned(32)));
  c16_t data_magb[ext_buffer_length] __attribute__((aligned(32)));
  c16_t data_magc[ext_buffer_length] __attribute__((aligned(32)));
  c16_t rxFext[frame_parms->nb_antennas_rx][ext_buffer_length] __attribute__((aligned(32)));
  c16_t chFext[nrOfLayers*frame_parms->nb_antennas_rx][ext_buffer_length] __attribute__((aligned(32)));
  c16_t rho[nrOfLayers][nrOfLayers][ext_buffer_length] __attribute__((aligned(32)));
  c16_t rxF_ch_maga  [nrOfLayers][ext_buffer_length] __attribute__((aligned(32)));
  c16_t rxF_ch_magb  [nrOfLayers][ext_buffer_length] __attribute__((aligned(32)));
  c16_t rxF_ch_magc  [nrOfLayers][ext_buffer_length] __attribute__((aligned(32)));
  memset(rxFext, 0, sizeof(rxFext));
  memset(chFext, 0, sizeof(chFext));

  int16_t scramblingSequence[G + 96] __attribute__((aligned(32)));

  // TS 38.211 8.3.1.1: c_init = n_ID * 2^15 + 1010, mirroring the PSSCH TX
  nr_codeword_unscrambling_expand(nr_codeword_scrambling_gold(G, 0, 1010, pssch_pdu->Nid), (G + 31) / 32, scramblingSequence);

  for (uint8_t symbol = start_symbol_index; symbol < (start_symbol_index + nr_of_symbols); symbol++) {

    uint8_t dmrs_symbol_flag = (ul_dmrs_symb_pos >> symbol) & 0x01;
    int dmrs_symbol;
    if (1) // this is averaging of the DMRS
      dmrs_symbol = dmrs_symbol_flag > 0 ? symbol : get_valid_dmrs_idx_for_channel_est(ul_dmrs_symb_pos, symbol);
    else { // average of channel estimates stored in first symbol
      int end_symbol = start_symbol_index + nr_of_symbols;
      dmrs_symbol = get_next_dmrs_symbol_in_slot(ul_dmrs_symb_pos, start_symbol_index, end_symbol);
    }
    int sci2_cnt_thissymb=0;
    if (dmrs_symbol_flag == 1) {
      if ((ul_dmrs_symb_pos >> ((symbol + 1) % frame_parms->symbols_per_slot)) & 0x01)
        AssertFatal(1==0,"Double DMRS configuration is not yet supported\n");

      dmrs_symbol = symbol;

      if (dmrs_config_type == 0) {
        // if no data in dmrs cdm group is 1 only even REs have no data
        // if no data in dmrs cdm group is 2 both odd and even REs have no data
        nb_re_pusch = rb_size *(12 - (num_dmrs_cdm_grps_no_data*6));
      }
      else {
        nb_re_pusch = rb_size *(12 - (num_dmrs_cdm_grps_no_data*4));
      }
    } 
    else {
      nb_re_pusch = rb_size * NR_NB_SC_PER_RB;
    }

    pusch_vars->ul_valid_re_per_slot[symbol] = nb_re_pusch;
    int buffer_length = ceil_mod(pusch_vars->ul_valid_re_per_slot[symbol] , 16);
    int16_t llrss[nrOfLayers][ceil_mod(buffer_length * qam_mod_order, 64)];

    LOG_D(PHY, "symbol %d: nb_re_pusch %d, DMRS symbl used for Chest :%d \n", symbol, nb_re_pusch, dmrs_symbol);
    //----------------------------------------------------------
    //--------------------- RBs extraction ---------------------
    //----------------------------------------------------------
    if (nb_re_pusch > 0) {
      LOG_D(NR_PHY,"extract RBs : frame   %d, slot %d symbol %d nb_re_pusch %d\n", frame,slot,symbol, nb_re_pusch);
      nr_pssch_extract_rbs(rxFSz, rxdataF, ext_buffer_length, rxFext,chFext,pusch_vars, slot, symbol, dmrs_symbol, dmrs_symbol_flag, bwp_start, rb_start, rb_size, nrOfLayers, num_dmrs_cdm_grps_no_data, dmrs_config_type, frame_parms);

      //----------------------------------------------------------
      //--------------------- Channel Scaling --------------------
      //----------------------------------------------------------
      nr_slsch_scale_channel(ext_buffer_length,
		             chFext,
                             frame_parms,
                             symbol,
                             dmrs_symbol_flag,
			     nrOfLayers,
                             nb_re_pusch,
                             rb_size,
                             shift_ch_ext);

      if (cl_done == 0) {
        nr_slsch_channel_level(ext_buffer_length,
			       chFext,
                               frame_parms,
                               avg,
                               symbol,
                               nb_re_pusch,
                               nrOfLayers,
                               rb_size);

        avgs = 0;

        for (aatx=0;aatx<nrOfLayers;aatx++)
          for (aarx=0;aarx<frame_parms->nb_antennas_rx;aarx++)
            avgs = cmax(avgs,avg[aatx*frame_parms->nb_antennas_rx+aarx]);

        pusch_vars->log2_maxh = (log2_approx(avgs) >> 1) + ad_shift;
        if (pusch_vars->log2_maxh < 0) {
          pusch_vars->log2_maxh = 0;
        }
        cl_done = 1;
      }

      //----------------------------------------------------------
      //--------------------- Channel Compensation ---------------
      //----------------------------------------------------------
      memset(rho, 0, sizeof(rho));
      uint8_t qam_orders[nrOfLayers];
      for (int l = 0; l < nrOfLayers; l++)
        qam_orders[l] = qam_mod_order;
      nr_channel_compensation(ext_buffer_length,
                              ext_buffer_length,
                              frame_parms->nb_antennas_rx,
                              nrOfLayers,
                              rxFext,
                              (c16_t(*)[frame_parms->nb_antennas_rx][ext_buffer_length])chFext,
                              rxF_ch_maga,
                              rxF_ch_magb,
                              rxF_ch_magc,
                              pusch_vars->rxdataF_comp,
                              nrOfLayers > 1 ? rho : NULL,
                              (c16_t){.r = INT16_MAX},
                              qam_orders,
                              symbol,
                              pusch_vars->log2_maxh);

      /*---------------------------------------------------------------------------------------------------- */
      /*--------------------  LLRs computation  -------------------------------------------------------------*/
      /*-----------------------------------------------------------------------------------------------------*/
      int sci1_offset=0;
      if (symbol <= pssch_pdu->pscch_numsym) { 
        pusch_vars->ul_valid_re_per_slot[symbol] -= sci1_re_per_symb;
        sci1_offset=sci1_re_per_symb;
      }
      AssertFatal(nrOfLayers == 1, "Only 1 SL layer for now\n");
      if (sci2_left>0){
          LOG_D(NR_PHY, "valid_re_per_slot[%d] %d\n", symbol, pusch_vars->ul_valid_re_per_slot[symbol]);
          int available_sci2_res_in_symb = pusch_vars->ul_valid_re_per_slot[symbol];
	  int slsch_res_in_symbol;
	  LOG_D(NR_PHY,"available_sci2_res_in_symb[%d] %d (sci1_re %d)\n",symbol,available_sci2_res_in_symb,sci1_re_per_symb);
	  int sci2_cnt_prev = sci2_cnt;
	  if (available_sci2_res_in_symb < sci2_left) {
	     sci2_cnt += available_sci2_res_in_symb; // take all of the PSSCH REs for SCI2
	     memcpy(&sci2_llrs[2*sci2_cnt_prev],&pusch_vars->rxdataF_comp[0][(symbol * (off + rb_size * NR_NB_SC_PER_RB))+sci1_offset],
	                       available_sci2_res_in_symb*sizeof(int32_t));
             sci2_left-= available_sci2_res_in_symb;
	     LOG_D(NR_PHY,"SCI2 taking all available REs. sci2_left %d\n",sci2_left);
	     pusch_vars->ul_valid_re_per_slot[symbol] = 0;
	     sci2_cnt_thissymb=available_sci2_res_in_symb;
	  }
	  else { // we finish SCI2 off here
      // No SCI-1 RE offset is present after the PSCCH symbols.
      memcpy(&sci2_llrs[2 * sci2_cnt_prev],
             &pusch_vars->rxdataF_comp[0][(symbol * (off + rb_size * NR_NB_SC_PER_RB)) + sci1_offset],
			         sci2_left*sizeof(int32_t));
	       slsch_res_in_symbol=available_sci2_res_in_symb-sci2_left;
	       LOG_D(NR_PHY, "SCI2 taking %d REs, SLSCH taking %d\n", sci2_left, slsch_res_in_symbol);
	       pusch_vars->ul_valid_re_per_slot[symbol]=slsch_res_in_symbol;
	       sci2_cnt_thissymb=sci2_left;
               sci2_left=0;
	       //unscramble the SCI2 payload
	       // SCI-2 is a PSSCH channel: c_init = (Nid<<15)+1010 (TS 38.211 8.3.1.1),
	       // matching the TX nr_sci_scrambling(sci2_flag=1). Use the PSSCH descrambler
	       // nr_codeword_unscrambling(): its init is (n_RNTI<<15)+(q<<14)+Nid, so with
	       // n_RNTI=pssch_pdu->Nid, q=0, Nid=1010 we get exactly (pssch_pdu->Nid<<15)+1010,
	       // over the full Gsci2 = sci2_re*2 QPSK LLRs. (The previous nr_pdcch_unscrambling()
	       // used the PDCCH init (1010<<16)+Nid and only sci2_re values -- both wrong.)
	       memcpy(unscrambled_sci2_llrs, sci2_llrs, sizeof(int16_t) * sci2_re * 2);
	       nr_codeword_unscrambling(unscrambled_sci2_llrs, sci2_re * 2, 0, 1010, pssch_pdu->Nid);
	       uint64_t sci_estimation[2]={0};
               uint32_t crc = polar_decoder_int16(unscrambled_sci2_llrs,
                                                  sci_estimation,
                                                  1,
                                                  NR_POLAR_SCI2_MESSAGE_TYPE,
                                                  pssch_pdu->sci2_len,
                                                  sci2_re);
	       // send SCI indication with SCI2 payload and get SLSCH information if CRC is OK
	       // LLR-energy / non-zero count over the sci2_re*2 QPSK LLRs: if ~0 the SCI-2
	       // REs were not extracted (wrong positions / bad equalization); if healthy but
	       // the CRC fails, the ordering/length/scrambling across symbols is wrong.
      long sci2_e = 0;
      int sci2_nz = 0;
      for (int i = 0; i < sci2_re * 2; i++) {
        sci2_e += (long)unscrambled_sci2_llrs[i] * unscrambled_sci2_llrs[i];
        if (unscrambled_sci2_llrs[i])
          sci2_nz++;
      }
      LOG_D(NR_PHY,
            "SCI2 DECODE %d.%d: crc=%x (%s) Nid=%d sci2_len=%d sci2_re=%d llr_energy=%ld llr_nz=%d/%d payload=0x%llx\n",
            frame,
            slot,
            crc,
            crc == 0 ? "OK" : "FAIL",
            pssch_pdu->Nid,
            pssch_pdu->sci2_len,
            sci2_re,
            sci2_e,
            sci2_nz,
            sci2_re * 2,
            (unsigned long long)sci_estimation[0]);
      if (crc == 0) {
        ue->SL_UE_PHY_PARAMS.pssch.rx_sci2_ok++;
	       sl_nr_sci_indication_t sci_ind={0}; 
               sci_ind.sfn = frame;
               sci_ind.slot = slot;
               sci_ind.sensing_result = 0;
               sci_ind.pssch_rsrp = 0; // setting this flag to zero; measuring from sci1
               sci_ind.sci_pdu[sci_ind.number_of_SCIs].sci_format_type = SL_SCI_FORMAT_2_ON_PSSCH;
               sci_ind.sci_pdu[sci_ind.number_of_SCIs].subch_index = 0;
               sci_ind.sci_pdu[sci_ind.number_of_SCIs].pscch_rsrp = 0; // setting this flag to zero; measuring from sci1
               sci_ind.sci_pdu[sci_ind.number_of_SCIs].sci_payloadlen = pssch_pdu->sci2_len;
               sci_ind.sci_pdu[sci_ind.number_of_SCIs].Nid = pssch_pdu->Nid;
 
               memcpy(sci_ind.sci_pdu[sci_ind.number_of_SCIs].sci_payloadBits,&sci_estimation,8);
               sci_ind.number_of_SCIs++;
               nr_sidelink_indication_t sl_indication = {.module_id = ue->Mod_id,
                                                         .hfn_rx = proc->hfn_rx,
                                                         .frame_rx = proc->frame_rx,
                                                         .slot_rx = proc->nr_slot_rx,
                                                         .hfn_tx = proc->hfn_tx,
                                                         .frame_tx = proc->frame_tx,
                                                         .slot_tx = proc->nr_slot_tx,
                                                         .slot_type = SIDELINK_SLOT_TYPE_RX,
                                                         .sci_ind = &sci_ind,
                                                         .phy_data = phy_data};
	       ue->if_inst->sl_indication(&sl_indication);
	       LOG_D(NR_PHY,"Returning from SCI2 SL indication\n");
         } else {
           ue->SL_UE_PHY_PARAMS.pssch.rx_sci2_errors++;
         }
	  } //sci2_res_in_symbol
      } // (sci2 REs to handle)	
      LOG_D(NR_PHY, "symbol %d: PSSCH REs %d (sci1 %d,sci2 %d)\n", symbol, pusch_vars->ul_valid_re_per_slot[symbol], sci1_offset, sci2_cnt_thissymb);
      for (aatx=0; aatx < nrOfLayers; aatx++) {
        if ((sci1_offset > 0 || sci2_cnt_thissymb > 0) && (qam_mod_order > 2)) {
          const int reserved_re = sci1_offset + sci2_cnt_thissymb;
          const int data_re = pusch_vars->ul_valid_re_per_slot[symbol];
          const int comp_index = aatx * frame_parms->nb_antennas_rx;
          memcpy(data_symbols,
                 &pusch_vars->rxdataF_comp[comp_index][symbol * ext_buffer_length + reserved_re],
                 data_re * sizeof(*data_symbols));
          memcpy(data_maga, &rxF_ch_maga[aatx][reserved_re], data_re * sizeof(*data_maga));
          memcpy(data_magb, &rxF_ch_magb[aatx][reserved_re], data_re * sizeof(*data_magb));
          memcpy(data_magc, &rxF_ch_magc[aatx][reserved_re], data_re * sizeof(*data_magc));
          nr_compute_llr(data_symbols, data_maga, data_magb, data_magc, llrss[aatx], data_re, symbol, qam_mod_order);
        } else {
          const int comp_index = aatx * frame_parms->nb_antennas_rx;
          nr_compute_llr(&pusch_vars->rxdataF_comp[comp_index][symbol * ext_buffer_length + sci1_offset + sci2_cnt_thissymb],
                         rxF_ch_maga[aatx],
                         rxF_ch_magb[aatx],
                         rxF_ch_magc[aatx],
                         llrss[aatx],
                                pusch_vars->ul_valid_re_per_slot[symbol],
                                symbol,
                                qam_mod_order);
        }
      } // aatx
    /*
      if (nrOfLayers > 1) {
// layer demapping
      }
      */
	// Do unscrambling here
      int16_t *llr16 = (int16_t*)&llrs[rxdataF_ext_offset * qam_mod_order * nrOfLayers];
      int16_t *s = scramblingSequence + rxdataF_ext_offset * qam_mod_order * nrOfLayers;
      const int end = pusch_vars->ul_valid_re_per_slot[symbol] * qam_mod_order * nrOfLayers;
      for (int i = 0; i < end; i++)
        llr16[i] = llrss[0][i] * s[i];
      rxdataF_ext_offset += pusch_vars->ul_valid_re_per_slot[symbol];
    } // nb_re_pusch > 0
  } // symbol loop
}
