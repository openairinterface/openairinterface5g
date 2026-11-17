/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

/*! \file gNB_scheduler_uci.c
 * \brief MAC procedures related to UCI
 */

#include <softmodem-common.h>
#include "nr_mac_gNB.h"
#include "mac_proto.h"
#include "common/ran_context.h"
#include "common/utils/T/T.h"
#include "common/utils/nr/nr_common.h"
#include "nfapi/oai_integration/vendor_ext.h"

const int default_pucch_fmt[]       = {0,0,0,1,1,1,1,1,1,1,1,1,1,1,1,1};
const int default_pucch_firstsymb[] = {12,12,12,10,10,10,10,4,4,4,4,0,0,0,0,0};
const int default_pucch_numbsymb[]  = {2,2,2,2,4,4,4,4,10,10,10,10,14,14,14,14,14};
const int default_pucch_prboffset[] = {0,0,3,0,0,2,4,0,0,2,4,0,0,2,4,-1};
const int default_pucch_csset[]     = {2,3,3,2,4,4,4,2,4,4,4,2,4,4,4,4};

int nr_get_pucch_resource(NR_ControlResourceSet_t *coreset, NR_PUCCH_Config_t *pucch_Config, int CCEIndex)
{
  int r_pucch = -1;
  if(pucch_Config == NULL) {
    int n_rb,rb_offset;
    get_coreset_rballoc(coreset->frequencyDomainResources.buf, &n_rb, &rb_offset);
    const uint16_t N_cce = n_rb * coreset->duration / NR_NB_REG_PER_CCE;
    const int delta_PRI = 0;
    r_pucch = ((CCEIndex << 1) / N_cce) + (delta_PRI << 1);
  }
  return r_pucch;
}

static void set_r_pucch_parms(int rsetindex,
                              int r_pucch,
                              int bwp_size,
                              int *prb_start,
                              int *second_hop_prb,
                              int *nr_of_symbols,
                              int *start_symbol_index)
{
  // procedure described in 38.213 section 9.2.1
  int prboffset = (r_pucch % 8) / default_pucch_csset[rsetindex];
  int offset1 = default_pucch_prboffset[rsetindex] + prboffset;
  int offset2 = bwp_size - 1 - default_pucch_prboffset[rsetindex] - prboffset;
  *prb_start = (r_pucch >> 3) == 0 ? offset1 : offset2;
  *second_hop_prb = (r_pucch >> 3) == 0 ? offset2 : offset1;
  *nr_of_symbols = default_pucch_numbsymb[rsetindex];
  *start_symbol_index = default_pucch_firstsymb[rsetindex];
}

// This function configures pucch pdu fapi structure
static void nr_configure_pucch(nfapi_nr_pucch_pdu_t *pucch_pdu,
                               NR_ServingCellConfigCommon_t *scc,
                               NR_UE_info_t *UE,
                               int resource_id,
                               uint16_t O_csi,
                               uint16_t O_ack,
                               uint8_t O_sr,
                               int r_pucch,
                               const NR_beam_info_t *beam_info,
                               uint16_t ant_port_start,
                               uint16_t *ssi,
                               uint16_t num_ant)
{
  NR_PUCCH_FormatConfig_t *pucchfmt;
  NR_UE_UL_BWP_t *current_BWP = &UE->current_UL_BWP;
  pucch_pdu->bit_len_harq = O_ack;
  pucch_pdu->bit_len_csi_part1 = O_csi;
  NR_PUSCH_Config_t *pusch_Config = current_BWP->pusch_Config;
  long *pusch_id = pusch_Config ? pusch_Config->dataScramblingIdentityPUSCH : NULL;
  long *id0 = NULL;
  if (pusch_Config &&
      pusch_Config->dmrs_UplinkForPUSCH_MappingTypeA != NULL &&
      pusch_Config->dmrs_UplinkForPUSCH_MappingTypeA->choice.setup->transformPrecodingDisabled != NULL)
    id0 = pusch_Config->dmrs_UplinkForPUSCH_MappingTypeA->choice.setup->transformPrecodingDisabled->scramblingID0;
  else if (pusch_Config && pusch_Config->dmrs_UplinkForPUSCH_MappingTypeB != NULL &&
           pusch_Config->dmrs_UplinkForPUSCH_MappingTypeB->choice.setup->transformPrecodingDisabled != NULL)
    id0 = pusch_Config->dmrs_UplinkForPUSCH_MappingTypeB->choice.setup->transformPrecodingDisabled->scramblingID0;
  else id0 = scc->physCellId;

  NR_PUCCH_ConfigCommon_t *pucch_ConfigCommon = current_BWP->pucch_ConfigCommon;

  // hop flags and hopping id are valid for any BWP
  switch (pucch_ConfigCommon->pucch_GroupHopping){
  case 0 :
    // if neither, both disabled
    pucch_pdu->group_hop_flag = 0;
    pucch_pdu->sequence_hop_flag = 0;
    break;
  case 1 :
    // if enable, group enabled
    pucch_pdu->group_hop_flag = 1;
    pucch_pdu->sequence_hop_flag = 0;
    break;
  case 2 :
    // if disable, sequence disabled
    pucch_pdu->group_hop_flag = 0;
    pucch_pdu->sequence_hop_flag = 1;
    break;
  default:
    AssertFatal(1==0,"Group hopping flag %ld undefined (0,1,2) \n", pucch_ConfigCommon->pucch_GroupHopping);
  }

  if (pucch_ConfigCommon->hoppingId != NULL)
    pucch_pdu->hopping_id = *pucch_ConfigCommon->hoppingId;
  else
    pucch_pdu->hopping_id = *scc->physCellId;

  pucch_pdu->bwp_size  = current_BWP->BWPSize;
  pucch_pdu->bwp_start = current_BWP->BWPStart;
  pucch_pdu->subcarrier_spacing = current_BWP->scs;
  pucch_pdu->cyclic_prefix = (current_BWP->cyclicprefix==NULL) ? 0 : *current_BWP->cyclicprefix;

  NR_PUCCH_Config_t *pucch_Config = current_BWP->pucch_Config;
  if (r_pucch < 0 || pucch_Config) {
    LOG_D(NR_MAC, "pucch_acknak: Filling dedicated configuration for PUCCH\n");
    int res_found = 0;
    AssertFatal(pucch_Config->resourceToAddModList != NULL, "PUCCH resourceToAddModList is null\n");
    int n_list = pucch_Config->resourceToAddModList->list.count;
    AssertFatal(n_list > 0, "PUCCH resourceToAddModList is empty\n");

    // going through the list of PUCCH resources to find the one indexed by resource_id
    for (int i = 0; i < n_list; i++) {
      NR_PUCCH_Resource_t *pucchres = pucch_Config->resourceToAddModList->list.array[i];
      if (pucchres->pucch_ResourceId == resource_id) {
        res_found = 1;
        pucch_pdu->prb_start = pucchres->startingPRB;
        pucch_pdu->rnti = UE->rnti;
        // FIXME why there is only one frequency hopping flag
        // what about inter slot frequency hopping?
        pucch_pdu->freq_hop_flag = pucchres->intraSlotFrequencyHopping ? 1 : 0;
        pucch_pdu->second_hop_prb = pucchres->secondHopPRB!= NULL ?  *pucchres->secondHopPRB : 0;
        switch(pucchres->format.present) {
          case NR_PUCCH_Resource__format_PR_format0 :
            pucch_pdu->format_type = 0;
            pucch_pdu->initial_cyclic_shift = pucchres->format.choice.format0->initialCyclicShift;
            pucch_pdu->nr_of_symbols = pucchres->format.choice.format0->nrofSymbols;
            pucch_pdu->start_symbol_index = pucchres->format.choice.format0->startingSymbolIndex;
            pucch_pdu->sr_flag = O_sr;
            pucch_pdu->prb_size = 1;
            break;
          case NR_PUCCH_Resource__format_PR_format1 :
            pucch_pdu->format_type = 1;
            pucch_pdu->initial_cyclic_shift = pucchres->format.choice.format1->initialCyclicShift;
            pucch_pdu->nr_of_symbols = pucchres->format.choice.format1->nrofSymbols;
            pucch_pdu->start_symbol_index = pucchres->format.choice.format1->startingSymbolIndex;
            pucch_pdu->time_domain_occ_idx = pucchres->format.choice.format1->timeDomainOCC;
            pucch_pdu->sr_flag = O_sr;
            pucch_pdu->prb_size = 1;
            break;
          case NR_PUCCH_Resource__format_PR_format2 :
            pucch_pdu->format_type = 2;
            pucch_pdu->sr_flag = O_sr;
            pucch_pdu->nr_of_symbols = pucchres->format.choice.format2->nrofSymbols;
            pucch_pdu->start_symbol_index = pucchres->format.choice.format2->startingSymbolIndex;
            pucch_pdu->data_scrambling_id = pusch_id ? *pusch_id : *scc->physCellId;
            pucch_pdu->dmrs_scrambling_id = id0 ? *id0 : *scc->physCellId;
            pucch_pdu->prb_size = compute_pucch_prb_size(pucchres->format.choice.format2->nrofPRBs,
                                                         O_csi,
                                                         O_ack,
                                                         O_sr,
                                                         pucch_Config->format2->choice.setup->maxCodeRate,
                                                         2,
                                                         pucchres->format.choice.format2->nrofSymbols,
                                                         8);
            pucch_pdu->bit_len_csi_part1 = O_csi;
            break;
          case NR_PUCCH_Resource__format_PR_format3 :
            pucch_pdu->format_type = 3;
            pucch_pdu->nr_of_symbols = pucchres->format.choice.format3->nrofSymbols;
            pucch_pdu->start_symbol_index = pucchres->format.choice.format3->startingSymbolIndex;
            pucch_pdu->data_scrambling_id = pusch_id ? *pusch_id : *scc->physCellId;
            if (pucch_Config->format3 == NULL) {
              pucch_pdu->pi_2bpsk = 0;
              pucch_pdu->add_dmrs_flag = 0;
            }
            else {
              pucchfmt = pucch_Config->format3->choice.setup;
              pucch_pdu->pi_2bpsk = pucchfmt->pi2BPSK ? 1 : 0;
              pucch_pdu->add_dmrs_flag = pucchfmt->additionalDMRS ? 1 : 0;
            }
            int f3_dmrs_symbols = get_f3_dmrs_symbols(pucchres, pucch_Config);
            pucch_pdu->prb_size = compute_pucch_prb_size(pucchres->format.choice.format3->nrofPRBs,
                                                         O_csi,
                                                         O_ack,
                                                         O_sr,
                                                         pucch_Config->format3->choice.setup->maxCodeRate,
                                                         2 - pucch_pdu->pi_2bpsk,
                                                         pucchres->format.choice.format3->nrofSymbols - f3_dmrs_symbols,
                                                         12);
            pucch_pdu->bit_len_csi_part1 = O_csi;
            break;
          case NR_PUCCH_Resource__format_PR_format4 :
            pucch_pdu->format_type = 4;
            pucch_pdu->nr_of_symbols = pucchres->format.choice.format4->nrofSymbols;
            pucch_pdu->start_symbol_index = pucchres->format.choice.format4->startingSymbolIndex;
            pucch_pdu->pre_dft_occ_len = pucchres->format.choice.format4->occ_Length;
            pucch_pdu->pre_dft_occ_idx = pucchres->format.choice.format4->occ_Index;
            pucch_pdu->data_scrambling_id = pusch_id!= NULL ? *pusch_id : *scc->physCellId;
            if (pucch_Config->format3 == NULL) {
              pucch_pdu->pi_2bpsk = 0;
              pucch_pdu->add_dmrs_flag = 0;
            }
            else {
              pucchfmt = pucch_Config->format3->choice.setup;
              pucch_pdu->pi_2bpsk = pucchfmt->pi2BPSK != NULL;
              pucch_pdu->add_dmrs_flag = pucchfmt->additionalDMRS != NULL;
            }
            pucch_pdu->bit_len_csi_part1 = O_csi;
            break;
          default :
            AssertFatal(1==0,"Undefined PUCCH format \n");
        }
      }
    }
    AssertFatal(res_found == 1, "No PUCCH resource found corresponding to id %d\n", resource_id);
    LOG_D(NR_MAC,
          "Configure pucch: pucch_pdu->format_type %d pucch_pdu->bit_len_harq %d, pucch->pdu->bit_len_csi %d\n",
          pucch_pdu->format_type,
          pucch_pdu->bit_len_harq,
          pucch_pdu->bit_len_csi_part1);
  } else { // this is the default PUCCH configuration, PUCCH format 0 or 1
    LOG_D(NR_MAC,
          "pucch_acknak: Filling default PUCCH configuration from Tables (r_pucch %d, pucch_Config %p)\n",
          r_pucch,
          pucch_Config);
    int rsetindex = *pucch_ConfigCommon->pucch_ResourceCommon;
    int prb_start, second_hop_prb, nr_of_symb, start_symb;
    set_r_pucch_parms(rsetindex,
                      r_pucch,
                      pucch_pdu->bwp_size,
                      &prb_start,
                      &second_hop_prb,
                      &nr_of_symb,
                      &start_symb);

    pucch_pdu->prb_start = prb_start;
    pucch_pdu->rnti = UE->rnti;
    pucch_pdu->freq_hop_flag = 1;
    pucch_pdu->second_hop_prb = second_hop_prb;
    pucch_pdu->format_type = default_pucch_fmt[rsetindex];
    int initial_cyclic_shift_idx = (r_pucch % 8) % default_pucch_csset[rsetindex];
    if (rsetindex == 3 || rsetindex == 7 || rsetindex == 11)
      pucch_pdu->initial_cyclic_shift = initial_cyclic_shift_idx * 6;
    else if (rsetindex == 1 || rsetindex == 2)
      pucch_pdu->initial_cyclic_shift = initial_cyclic_shift_idx * 4;
    else
      pucch_pdu->initial_cyclic_shift = initial_cyclic_shift_idx * 3;
    pucch_pdu->nr_of_symbols = nr_of_symb;
    pucch_pdu->start_symbol_index = start_symb;
    if (pucch_pdu->format_type == 1)
      pucch_pdu->time_domain_occ_idx = 0; // check this!!
    pucch_pdu->sr_flag = O_sr;
    pucch_pdu->prb_size=1;
  }
  // Beamforming
  pucch_pdu->beamforming.num_prgs = 1;
  pucch_pdu->beamforming.prg_size = pucch_pdu->prb_size;
  pucch_pdu->beamforming.dig_bf_interface = 1;
  const uint16_t fapi_beam = convert_to_fapi_beam(UE->UE_beam_index, beam_info);
  pucch_pdu->beamforming.prgs_list[0].dig_bf_interface_list[0].beam_idx = fapi_beam;
  pucch_pdu->param_v4.numSpatialStreamIndices = num_ant;
  for (int i = 0; i < num_ant; i++)
    pucch_pdu->param_v4.spatialStreamIndices[i] = ssi[ant_port_start + i];
}

static void nr_fill_nfapi_pucch(nr_cell_sched_t *cell, frame_t frame, slot_t slot, const NR_sched_pucch_t *pucch, NR_UE_info_t* UE)
{

  const int index = ul_buffer_index(pucch->frame,
                                    pucch->ul_slot,
                                    cell->frame_structure.numb_slots_frame,
                                    cell->UL_tti_req_ahead_size);
  nfapi_nr_ul_tti_request_t *future_ul_tti_req = &cell->UL_tti_req_ahead[index];
  if (future_ul_tti_req->SFN != pucch->frame || future_ul_tti_req->Slot != pucch->ul_slot)
    LOG_W(NR_MAC,
          "Current %d.%d : future UL_tti_req's frame.slot %4d.%2d does not match PUCCH %4d.%2d\n",
          frame,slot,
          future_ul_tti_req->SFN,
          future_ul_tti_req->Slot,
          pucch->frame,
          pucch->ul_slot);

  // n_pdus is number of pdus, so, in the array, it is the index of the next free element
  if (future_ul_tti_req->n_pdus >= sizeofArray(future_ul_tti_req->pdus_list) ) {
    LOG_E(NR_MAC,
          "future_ul_tti_req->n_pdus %d is full, slot: %d, sr flag %d dropping request\n",
	  future_ul_tti_req->n_pdus,
	  pucch->ul_slot,
	  pucch->sr_flag);
    return;
  }
  future_ul_tti_req->pdus_list[future_ul_tti_req->n_pdus].pdu_type = NFAPI_NR_UL_CONFIG_PUCCH_PDU_TYPE;
  future_ul_tti_req->pdus_list[future_ul_tti_req->n_pdus].pdu_size = sizeof(nfapi_nr_pucch_pdu_t);
  nfapi_nr_pucch_pdu_t *pucch_pdu = &future_ul_tti_req->pdus_list[future_ul_tti_req->n_pdus].pucch_pdu;
  memset(pucch_pdu, 0, sizeof(nfapi_nr_pucch_pdu_t));
  future_ul_tti_req->n_pdus += 1;

  LOG_D(NR_MAC,
        "%s %4d.%2d Scheduling pucch reception in %4d.%2d: bits SR %d, DAI %d, CSI %d on res %d\n",
        pucch->dai_c>0 ? "pucch_acknack" : "",
        frame,
        slot,
        pucch->frame,
        pucch->ul_slot,
        pucch->sr_flag,
        pucch->dai_c,
        pucch->csi_bits,
        pucch->resource_indicator);
  NR_COMMON_channels_t *common_ch = &cell->common_channels;
  NR_ServingCellConfigCommon_t *scc = common_ch->ServingCellConfigCommon;

  LOG_D(NR_MAC,
        "%4d.%2d Calling nr_configure_pucch (pucch_Config %p,r_pucch %d) pucch to be scheduled in %4d.%2d\n",
        frame,
        slot,
        UE->current_UL_BWP.pucch_Config,
        pucch->r_pucch,
        pucch->frame,
        pucch->ul_slot);

  const uint16_t ant_ports_to_use = pucch->beam_idx * cell->radio_config.pusch_AntennaPorts;
  nr_configure_pucch(pucch_pdu,
                     scc,
                     UE,
                     pucch->resource_id,
                     pucch->csi_bits,
                     pucch->dai_c,
                     pucch->sr_flag,
                     pucch->r_pucch,
                     &cell->beam_info,
                     ant_ports_to_use,
                     cell->radio_config.spatial_stream_index,
                     cell->radio_config.pusch_AntennaPorts);
}

//Differential RSRP values Table 10.1.6.1-2 from 38.133
//Stored the upper limits[MAX RSRP Value]
static const int diff_rsrp_ssb_csi_meas_10_1_6_1_2[16] = {
    0,
    -2,
    -4,
    -6,
    -8,
    -10,
    -12,
    -14,
    -16,
    -18, // 0 - 9
    -20,
    -22,
    -24,
    -26,
    -28,
    -30 // 10 - 15
};

static int get_pucch_index(int frame, int slot, const frame_structure_t *fs, int sched_pucch_size)
{
  // PUCCH structures are indexed by slot in the PUCCH period determined by sched_pucch_size number of UL slots
  // this functions return the index to the structure for slot passed to the function
  const int n_ul_slots_period = get_ul_slots_per_period(fs);
  const int n_ul_slots_frame = get_ul_slots_per_frame(fs);
  // (frame * n_ul_slots_frame) adds up the number of UL slots in the previous frames
  const int frame_start      = frame * n_ul_slots_frame;
  // ((slot / nr_slots_period) * n_ul_slots_period) adds up the number of UL slots in the previous TDD periods of this frame
  const int ul_period_start  = (slot / fs->numb_slots_period) * n_ul_slots_period;
  // ((slot % nr_slots_period) - first_ul_slot_period) gives the progressive number of the slot in this TDD period
  int ul_period_slot = -1;
  for (int i = 0; i <= slot % fs->numb_slots_period; i++) {
    if (is_ul_slot(i, fs)) {
      ul_period_slot++;
    }
  }
  LOG_D(NR_MAC,
        "PUCCH frame/slot:  request %4d.%2d:frame_start %d,ul_period_start %d, ul_period_slot %d  pucch_index %d pucch_size %d "
        "scheduling PUCCH\n",
        frame,
        slot,
        frame_start,
        ul_period_start,
        ul_period_slot,
        ((frame_start + ul_period_start + ul_period_slot) % sched_pucch_size),
        sched_pucch_size);
  // the sum gives the index of current UL slot in the frame which is normalized wrt sched_pucch_size
  return (frame_start + ul_period_start + ul_period_slot) % sched_pucch_size;
}

static void schedule_pucch_core(nr_cell_sched_t *cell, gNB_MAC_INST *nrmac, NR_UE_info_t *UE, frame_t frame, slot_t slot)
{
  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
  const int pucch_index = get_pucch_index(frame, slot, &cell->frame_structure, sched_ctrl->sched_pucch_size);
  NR_sched_pucch_t *curr_pucch = &UE->UE_sched_ctrl.sched_pucch[pucch_index];
  if (!curr_pucch->active)
    return;
  if (frame != curr_pucch->frame || slot != curr_pucch->ul_slot) {
    LOG_E(NR_MAC,
          "PUCCH frame/slot mismatch: current %4d.%2d vs. request %4d.%2d: not scheduling PUCCH\n",
          curr_pucch->frame,
          curr_pucch->ul_slot,
          frame,
          slot);
    memset(curr_pucch, 0, sizeof(*curr_pucch));;
    return;
  }

  const uint16_t O_ack = curr_pucch->dai_c;
  const uint16_t O_csi = curr_pucch->csi_bits;
  const uint8_t O_sr = curr_pucch->sr_flag;
  LOG_D(NR_MAC,
        "Scheduling PUCCH[%d] RX for UE %04x in %4d.%2d O_ack %d, O_sr %d, O_csi %d\n",
        pucch_index,
        UE->rnti,
        curr_pucch->frame,
        curr_pucch->ul_slot,
        O_ack,O_sr,
        O_csi);
  nr_fill_nfapi_pucch(cell, frame, slot, curr_pucch, UE);
  memset(curr_pucch, 0, sizeof(*curr_pucch));
}

void nr_schedule_pucch(gNB_MAC_INST *nrmac, nr_cell_sched_t *cell, frame_t frame, slot_t slot)
{
  if (!is_ul_slot(slot, &cell->frame_structure))
    return;

  FOR_EACH_RA_UE(&nrmac->UE_info, init_UE) {
    if (init_UE->pcell != cell)
      continue;
    if (init_UE->ra->ra_state == nrRA_WAIT_Msg4_MsgB_ACK)
      schedule_pucch_core(cell, nrmac, init_UE, frame, slot);
  }

  FOR_EACH_CONNECTED_UE(&nrmac->UE_info, UE) {
    if (UE->pcell != cell)
      continue;
    schedule_pucch_core(cell, nrmac, UE, frame, slot);
  }
}

static bool test_pucch23_vrb_occupation(NR_PUCCH_Resource_t *pucchres, uint16_t *vrb_map_UL, int bwp_start)
{
  if (!pucchres)
    return false;
  int start = pucchres->startingPRB;
  int len = 1;
  uint64_t mask = 0;
  switch(pucchres->format.present) {
    case NR_PUCCH_Resource__format_PR_format2 :
      len = pucchres->format.choice.format2->nrofPRBs;
      mask = SL_to_bitmap(pucchres->format.choice.format2->startingSymbolIndex, pucchres->format.choice.format2->nrofSymbols);
      break;
    case NR_PUCCH_Resource__format_PR_format3 :
      len = pucchres->format.choice.format3->nrofPRBs;
      mask = SL_to_bitmap(pucchres->format.choice.format3->startingSymbolIndex, pucchres->format.choice.format3->nrofSymbols);
      break;
    case NR_PUCCH_Resource__format_PR_format4:
      mask = SL_to_bitmap(pucchres->format.choice.format4->startingSymbolIndex, pucchres->format.choice.format4->nrofSymbols);
      break;
    default:
      AssertFatal(false, "Invalid PUCCH format type\n");
  }
  // verify resources are free
  for (int i = start; i < start + len; ++i) {
    if((vrb_map_UL[i + bwp_start] & mask) != 0) {
      return false;
    }
  }
  return true;
}

static void set_pucch23_vrb_occupation(NR_PUCCH_Resource_t *pucchres, uint16_t *vrb_map_UL, int bwp_start)
{
  int start = pucchres->startingPRB;
  int len = 1;
  uint64_t mask = 0;
  switch(pucchres->format.present) {
    case NR_PUCCH_Resource__format_PR_format2 :
      len = pucchres->format.choice.format2->nrofPRBs;
      mask = SL_to_bitmap(pucchres->format.choice.format2->startingSymbolIndex, pucchres->format.choice.format2->nrofSymbols);
      break;
    case NR_PUCCH_Resource__format_PR_format3 :
      len = pucchres->format.choice.format3->nrofPRBs;
      mask = SL_to_bitmap(pucchres->format.choice.format3->startingSymbolIndex, pucchres->format.choice.format3->nrofSymbols);
      break;
    case NR_PUCCH_Resource__format_PR_format4:
      mask = SL_to_bitmap(pucchres->format.choice.format4->startingSymbolIndex, pucchres->format.choice.format4->nrofSymbols);
      break;
    default:
      AssertFatal(false, "Invalid PUCCH format type\n");
  }
  // reserve resources
  for (int i = start; i < start + len; ++i)
    vrb_map_UL[i + bwp_start] |= mask;
}

static NR_PUCCH_Resource_t *get_pucch_resource(const NR_PUCCH_Config_t *pucch_Config, const NR_PUCCH_ResourceId_t *resource_id)
{
  DevAssert(resource_id);
  DevAssert(pucch_Config->resourceSetToAddModList);
  for (int n = 0; n < pucch_Config->resourceToAddModList->list.count; n++) {
    NR_PUCCH_Resource_t *resource = pucch_Config->resourceToAddModList->list.array[n];
    if (resource->pucch_ResourceId == *resource_id)
      return resource;
  }
  LOG_E(NR_MAC, "Couldn't find PUCCH resource with ID %ld\n", *resource_id);
  return NULL;
}

static bool set_simultaneous_harqcsi(const NR_PUCCH_Config_t *pucch_Config, const NR_PUCCH_Resource_t *pucchres)
{
  if (!pucch_Config || !pucchres)
    return false;
  switch(pucchres->format.present) {
    case NR_PUCCH_Resource__format_PR_format2 :
      return pucch_Config->format2->choice.setup->simultaneousHARQ_ACK_CSI != NULL;
    case NR_PUCCH_Resource__format_PR_format3 :
      return pucch_Config->format3->choice.setup->simultaneousHARQ_ACK_CSI != NULL;
    case NR_PUCCH_Resource__format_PR_format4:
      return pucch_Config->format4->choice.setup->simultaneousHARQ_ACK_CSI != NULL;
    default:
      return false;
  }
  return false;
}

// to schedule periodic CSI measurement reporting reception
void nr_csi_meas_reporting(gNB_MAC_INST *nrmac, nr_cell_sched_t *cell, frame_t frame, slot_t slot)
{
  const NR_ServingCellConfigCommon_t *scc = cell->common_channels.ServingCellConfigCommon;
  const int NTN_gNB_Koffset = get_NTN_Koffset(scc);

  FOR_EACH_CONNECTED_UE(&nrmac->UE_info, UE) {
    if (UE->pcell != cell)
      continue;
    NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
    NR_UE_UL_BWP_t *ul_bwp = &UE->current_UL_BWP;
    const int n_slots_frame = cell->frame_structure.numb_slots_frame;
    if (!nr_mac_ue_is_active(UE) && !get_softmodem_params()->phy_test) {
      continue;
    }
    const NR_CSI_MeasConfig_t *csi_measconfig = UE->sc_info.csi_MeasConfig;
    if (!csi_measconfig)
      continue;
    AssertFatal(csi_measconfig->csi_ReportConfigToAddModList->list.count > 0, "NO CSI report configuration available");
    NR_PUCCH_Config_t *pucch_Config = ul_bwp->pucch_Config;

    for (int csi_report_id = 0; csi_report_id < csi_measconfig->csi_ReportConfigToAddModList->list.count; csi_report_id++) {
      NR_CSI_ReportConfig_t *csirep = csi_measconfig->csi_ReportConfigToAddModList->list.array[csi_report_id];
      if (csirep->reportConfigType.present != NR_CSI_ReportConfig__reportConfigType_PR_periodic)
        continue;

      const NR_PUCCH_CSI_Resource_t *pucchcsires = csirep->reportConfigType.choice.periodic->pucch_CSI_ResourceList.list.array[0];
      if(pucchcsires->uplinkBandwidthPartId > 1) {
        LOG_E(NR_MAC, "Invalid PUCCH BWP ID %ld, we only configure BWP up to 1\n", pucchcsires->uplinkBandwidthPartId);
        continue;
      }
      // we schedule CSI reporting max_fb_time slots in advance
      int period, offset;
      csi_period_offset(csirep, NULL, &period, &offset);
      const fsn_t sched = get_fb_frame_slot(frame, slot, ul_bwp->max_fb_time, n_slots_frame, NTN_gNB_Koffset);
      // prepare to schedule csi measurement reception according to 5.2.1.4 in 38.214
      if (!is_periodic_occasion(sched.f, sched.s, n_slots_frame, period, offset))
        continue;

      AssertFatal(is_ul_slot(sched.s, &cell->frame_structure), "CSI reporting slot %d is not set for an uplink slot\n", sched.s);
      LOG_D(NR_MAC, "CSI reporting in frame %d slot %d CSI report ID %ld\n", sched.f, sched.s, csirep->reportConfigId);
      const int pucch_index = get_pucch_index(sched.f, sched.s, &cell->frame_structure, sched_ctrl->sched_pucch_size);
      NR_sched_pucch_t *curr_pucch = &sched_ctrl->sched_pucch[pucch_index];
      if (curr_pucch->active) {
        LOG_E(NR_MAC, "CSI structure is scheduled in advance. It should be free!\n");
        memset(curr_pucch, 0, sizeof(*curr_pucch));
      }

      // going through the list of PUCCH resources to find the one indexed by resource_id
      NR_beam_alloc_t beam = beam_allocation_procedure(&cell->beam_info, sched.f, sched.s, UE->UE_beam_index, n_slots_frame);
      AssertFatal(beam.idx >= 0, "Cannot allocate CSI measurements on PUCCH in any available beam\n");
      curr_pucch->beam_idx = beam.idx;
      const int n_slots_frame = cell->frame_structure.numb_slots_frame;
      const int index = ul_buffer_index(sched.f, sched.s, n_slots_frame, cell->vrb_map_UL_size);
      NR_PUCCH_Resource_t *csires = get_pucch_resource(pucch_Config, &pucchcsires->pucch_Resource);
      bool ret = test_pucch23_vrb_occupation(csires,
                                             &cell->common_channels.vrb_map_UL[beam.idx][index * MAX_BWP_SIZE],
                                             ul_bwp->BWPStart);
      if (!ret) {
        LOG_E(NR_MAC, "Resources not free to schedule CSI report\n");
        reset_beam_status(&cell->beam_info, sched.f, sched.s, UE->UE_beam_index, n_slots_frame, beam.new_beam);
        continue;
      }
      set_pucch23_vrb_occupation(csires, &cell->common_channels.vrb_map_UL[beam.idx][index * MAX_BWP_SIZE], ul_bwp->BWPStart);
      curr_pucch->simultaneous_harqcsi = set_simultaneous_harqcsi(pucch_Config, csires);
      curr_pucch->r_pucch = -1;
      curr_pucch->frame = sched.f;
      curr_pucch->ul_slot = sched.s;
      curr_pucch->resource_indicator = -1; // HARQ resource indicator
      curr_pucch->resource_id = pucchcsires->pucch_Resource;
      curr_pucch->csi_bits += nr_get_csi_bitlen(&UE->csi_report_template[csi_report_id]);
      curr_pucch->active = true;
    }
  }
}

static NR_BetaOffsets_t *get_beta_offset_config(const NR_UCI_OnPUSCH_t *uci_config)
{
  if (!uci_config->betaOffsets)
    return NULL;
  AssertFatal(uci_config->betaOffsets->present == NR_UCI_OnPUSCH__betaOffsets_PR_semiStatic,
              "Only semistatic beta for UCI on PUSCH supported\n");
  return uci_config->betaOffsets->choice.semiStatic;
}

static uint8_t configure_csi1_beta_offsets(const NR_UCI_OnPUSCH_t *uci_config, int n_bits)
{
  NR_BetaOffsets_t *betaoffsets = get_beta_offset_config(uci_config);
  if (betaoffsets) {
    if (n_bits <= 11 && betaoffsets->betaOffsetCSI_Part1_Index1)
      return *betaoffsets->betaOffsetCSI_Part1_Index1;
    if (n_bits > 11 && betaoffsets->betaOffsetCSI_Part1_Index2)
      return *betaoffsets->betaOffsetCSI_Part1_Index2;
  }
  // When the field is absent the UE applies the value 13 for CSI
  return 13;
}

static uint8_t configure_csi2_beta_offsets(const NR_UCI_OnPUSCH_t *uci_config, int n_bits)
{
  NR_BetaOffsets_t *betaoffsets = get_beta_offset_config(uci_config);
  if (betaoffsets) {
    if (n_bits <= 11 && betaoffsets->betaOffsetCSI_Part2_Index1)
      return *betaoffsets->betaOffsetCSI_Part2_Index1;
    if (n_bits > 11 && betaoffsets->betaOffsetCSI_Part2_Index2)
      return *betaoffsets->betaOffsetCSI_Part2_Index2;
  }
  // When the field is absent the UE applies the value 13 for CSI
  return 13;
}

static void compute_csi_on_pusch_bitlen(nfapi_nr_pusch_uci_t *uci_pdu, const nr_csi_report_t *csi_report)
{
  // CRI/RSRP or SSBRI/RSRP into CSI part 1 (same for SINR)
  int idx_len = csi_report->CSI_report_bitlen.cri_ssbri_bitlen * csi_report->CSI_report_bitlen.nb_ssbri_cri;
  if (csi_report->reportQuantity_type_r16 == NR_CSI_ReportConfig__ext2__reportQuantity_r16_PR_ssb_Index_SINR_r16
      || csi_report->reportQuantity_type_r16 == NR_CSI_ReportConfig__ext2__reportQuantity_r16_PR_cri_SINR_r16) {
    int diff_sinr_len = csi_report->CSI_report_bitlen.diff_sinr_bitlen * (csi_report->CSI_report_bitlen.nb_ssbri_cri - 1);
    uci_pdu->csi_part1_bit_length += csi_report->CSI_report_bitlen.sinr_bitlen + idx_len + diff_sinr_len;
  } else if (csi_report->reportQuantity_type == NR_CSI_ReportConfig__reportQuantity_PR_ssb_Index_RSRP
             || csi_report->reportQuantity_type == NR_CSI_ReportConfig__reportQuantity_PR_cri_RSRP) {
    int diff_rsrp_len = csi_report->CSI_report_bitlen.diff_rsrp_bitlen * (csi_report->CSI_report_bitlen.nb_ssbri_cri - 1);
    uci_pdu->csi_part1_bit_length += csi_report->CSI_report_bitlen.rsrp_bitlen + idx_len + diff_rsrp_len;
  } else
    AssertFatal(false, "reportQuantity type not supported\n");
}

bool nr_schedule_aperiodic_csi_report(NR_UE_info_t *UE, nfapi_nr_pusch_pdu_t *pusch_pdu, int trig_id)
{
  const NR_UE_UL_BWP_t *current_BWP = &UE->current_UL_BWP;
  if (!current_BWP->pusch_Config || !current_BWP->pusch_Config->uci_OnPUSCH) {
    LOG_E(NR_MAC, "Cannot schedule aperiodic CSI report without uci-OnPUSCH configured\n");
    return false;
  }
  const NR_CSI_MeasConfig_t *csi_measconfig = UE->sc_info.csi_MeasConfig;
  if (!csi_measconfig || !csi_measconfig->csi_ReportConfigToAddModList) {
    LOG_E(NR_MAC, "Cannot schedule aperiodic CSI report without CSI-ReportConfig\n");
    return false;
  }
  if (!csi_measconfig->aperiodicTriggerStateList
      || csi_measconfig->aperiodicTriggerStateList->present != NR_SetupRelease_CSI_AperiodicTriggerStateList_PR_setup) {
    LOG_E(NR_MAC, "Cannot schedule aperiodic CSI report without aperiodicTriggerStateList\n");
    return false;
  }
  int idx = trig_id - 1;
  if (idx >= csi_measconfig->aperiodicTriggerStateList->choice.setup->list.count) {
    LOG_E(NR_MAC, "Trigger idx %d exceeds the number of states in the list. Can't schedule aperiodic CSI report.\n", idx);
    return false;
  }
  bool found = false;
  NR_CSI_AperiodicTriggerState_t *trig_state = csi_measconfig->aperiodicTriggerStateList->choice.setup->list.array[idx];
  for (int k = 0; k < trig_state->associatedReportConfigInfoList.list.count; k++) {
    NR_CSI_ReportConfigId_t reportConfigId = trig_state->associatedReportConfigInfoList.list.array[k]->reportConfigId;
    for (int i = 0; i < csi_measconfig->csi_ReportConfigToAddModList->list.count; i++) {
      NR_CSI_ReportConfig_t *csirep = csi_measconfig->csi_ReportConfigToAddModList->list.array[i];
      if (csirep->reportConfigType.present != NR_CSI_ReportConfig__reportConfigType_PR_aperiodic
          || csirep->reportConfigId != reportConfigId)
        continue;
      found = true;
      compute_csi_on_pusch_bitlen(&pusch_pdu->pusch_uci, &UE->csi_report_template[i]);
    }
  }
  if (!found) {
    LOG_E(NR_MAC, "Couldn't find any CSI report associated with trigger state %d\n", trig_id);
    return false;
  }
  NR_UCI_OnPUSCH_t *uci_config = current_BWP->pusch_Config->uci_OnPUSCH->choice.setup;
  pusch_pdu->pusch_uci.alpha_scaling = uci_config->scaling;
  pusch_pdu->pusch_uci.beta_offset_csi1 = configure_csi1_beta_offsets(uci_config, pusch_pdu->pusch_uci.csi_part1_bit_length);
  pusch_pdu->pusch_uci.beta_offset_csi2 = configure_csi2_beta_offsets(uci_config, pusch_pdu->pusch_uci.csi_part2_bit_length);
  pusch_pdu->pdu_bit_map |= PUSCH_PDU_BITMAP_PUSCH_UCI;
  nr_timer_start(&UE->UE_sched_ctrl.aperiodic_csirep_trigger);  // restart the timer, we are scheduling aperiodic CSI report
  return true;
}

static void handle_dl_harq(nr_cell_sched_t *cell, NR_UE_info_t * UE, int8_t harq_pid, bool success, int harq_round_max)
{
  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
  NR_UE_harq_t *harq = &sched_ctrl->harq_processes[harq_pid];
  harq->feedback_slot = -1;
  harq->is_waiting = false;
  if (success) {
    if (harq->sched_pdsch.action)
      harq->sched_pdsch.action(cell, UE);
    finish_nr_dl_harq(sched_ctrl, harq_pid);
    if (harq->round == 0)
      olla_ack(&cell->dl_bler, &sched_ctrl->dl_olla_stats);
  } else if (harq->round >= harq_round_max - 1) {
    abort_nr_dl_harq(UE, harq_pid);
    LOG_D(NR_MAC, "retransmission error for UE %04x (total %"PRIu64")\n", UE->rnti, UE->mac_stats.dl.errors);
    olla_nack(&cell->dl_bler, &sched_ctrl->dl_olla_stats);
  } else {
    LOG_D(PHY,"NACK for: pid %d, ue %04x\n",harq_pid, UE->rnti);
    id_list_push_back(&sched_ctrl->retrans_dl_harq, harq_pid);
    harq->round++;
    olla_nack(&cell->dl_bler, &sched_ctrl->dl_olla_stats);
  }
}

// Referred Table 10.1.16.1-1 in 38.133 V16.7.0.
static int get_measured_sinr(int index)
{
  if (index < 0 || index > 127)
    return INT_MAX;

  return -235 + index * 5;
}

// Referred Table 10.1.16.1-2 in 38.133 V16.7.0.
static int get_diff_sinr(int index, int best_SINRx10)
{
  if (index <= 0)
    return best_SINRx10;
  if (index >= 15)
    return best_SINRx10 - 150;
  return best_SINRx10 - index * 10;
}

//returns the measured RSRP value (upper limit)
static bool get_measured_rsrp(uint8_t index, int *rsrp)
{
  *rsrp = -156 + index;
  if (index < 16 || index > 113)
    return false;
  return true;
}

//returns the differential RSRP value (upper limit)
static int get_diff_rsrp(uint8_t index, int strongest_rsrp)
{
  return strongest_rsrp + diff_rsrp_ssb_csi_meas_10_1_6_1_2[index];
}

static uint16_t pickandreverse_bits(const uint8_t *payload, uint16_t bitlen, uint8_t start_bit)
{
  uint16_t rev_bits = 0;
  for (int i = 0; i < bitlen; i++)
    rev_bits |= ((payload[(start_bit + i) / 8] >> ((start_bit + i) % 8)) & 0x01) << (bitlen - i - 1);
  return rev_bits;
}

static bool evaluate_sinr_report(nr_cell_sched_t *cell,
                                 NR_UE_info_t *UE,
                                 nr_csi_report_t *csi_report,
                                 const uint8_t *payload,
                                 int *cumul_bits,
                                 NR_CSI_ReportConfig__ext2__reportQuantity_r16_PR reportQuantity_type_r16)
{
  /*! As per the spec 38.212 and table:  6.3.1.1.2-12 in a single UCI sequence we can have multiple CSI_report
   * the number of CSI_report will depend on number of CSI resource sets that are configured in CSI-ResourceConfig RRC IE
   * From spec 38.331 from the IE CSI-ResourceConfig for SSB RSRP reporting we can configure only one resource set
   * From spec 38.214 section 5.2.1.2 For periodic and semi-persistent CSI Resource Settings, the number of CSI-RS Resource Sets
   * configured is limited to S=1
   */

  /** from 38.214 sec 5.2.1.4.2
  - if the UE is configured with the higher layer parameter groupBasedBeamReporting set to 'disabled', the UE is
    not required to update measurements for more than 64 CSI-RS and/or SSB resources, and the UE shall report in
    a single report nrofReportedRS (higher layer configured) different CRI or SSBRI for each report setting

  - if the UE is configured with the higher layer parameter groupBasedBeamReporting set to 'enabled', the UE is not
    required to update measurements for more than 64 CSI-RS and/or SSB resources, and the UE shall report in a
    single reporting instance two different CRI or SSBRI for each report setting, where CSI-RS and/or SSB
    resources can be received simultaneously by the UE either with a single spatial domain receive filter, or with
    multiple simultaneous spatial domain receive filter
  */
  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
  RSRP_report_list_t *sinr_report;
  long **index_list;
  switch (reportQuantity_type_r16) {
    case NR_CSI_ReportConfig__ext2__reportQuantity_r16_PR_ssb_Index_SINR_r16:
      sinr_report = &sched_ctrl->CSI_report.ssb_rsrp_report;
      index_list = csi_report->SSB_Index_list;
      break;
    case NR_CSI_ReportConfig__ext2__reportQuantity_r16_PR_cri_SINR_r16:
      sinr_report = &sched_ctrl->CSI_report.csirs_rsrp_report;
      index_list = csi_report->CSI_Index_list;
      break;
    default:
      AssertFatal(false, "Invalid RSRP report type\n");
  }

  sinr_report->nb = csi_report->CSI_report_bitlen.nb_ssbri_cri;
  uint16_t curr_payload;
  for (RSRP_report_t *i = sinr_report->r; i < sinr_report->r + sinr_report->nb; i++) {
    int bitlen = csi_report->CSI_report_bitlen.cri_ssbri_bitlen;
    curr_payload = pickandreverse_bits(payload, bitlen, *cumul_bits);
    const int idx = bitlen > 0 ? (curr_payload & ~(~1U << (bitlen - 1))) : 0;
    if (!index_list || idx >= csi_report->nb_resources) {
      LOG_E(NR_MAC, "UE %04x: reported SSBRI/CRI %d out of %d configured resources\n", UE->rnti, idx, csi_report->nb_resources);
      return false;
    }
    i->resource_id = *(index_list[idx]);
    LOG_D(MAC, "SSB/CSI-RS index = %d\n", i->resource_id);
    *cumul_bits += bitlen;
  }

  curr_payload = pickandreverse_bits(payload, 7, *cumul_bits);
  int sinr_index = curr_payload & 0x7f;
  *cumul_bits += 7;

  csi_report->nb_of_csi_ssb_report++;
  const int SINRx10 = get_measured_sinr(sinr_index);
  if (SINRx10 == INT_MAX) {
    LOG_E(NR_MAC, "UE %04x: reported SINR index %d invalid\n", UE->rnti, sinr_index);
    return true;
  }
  sinr_report->r[0].SINRx10 = SINRx10;

  for (RSRP_report_t *i = sinr_report->r + 1; i < sinr_report->r + sinr_report->nb; i++) {
    curr_payload = pickandreverse_bits(payload, 4, *cumul_bits);
    i->SINRx10 = get_diff_sinr(curr_payload & 0x0f, SINRx10);
    *cumul_bits += 4;
  }

  NR_mac_stats_t *stats = &UE->mac_stats;
  // including ssb SINR in mac stats
  stats->cumul_sinrx10 += sinr_report->r[0].SINRx10;
  stats->num_sinr_meas++;

  LOG_D(MAC, "Reported SSB-SINRx10 = %d\n", sinr_report->r[0].SINRx10);
  int snrx10 = sinr_report->r[0].SINRx10;
  bool force = cell->radio_config.disable_harq; // if no HARQ, link adaptation has only this
  olla_set_snr(&cell->dl_bler, snrx10, &sched_ctrl->dl_olla_stats, force);

  for (RSRP_report_t *r = sinr_report->r; r < sinr_report->r + sinr_report->nb; r++)
    if (r->resource_id < MAX_NUM_OF_SSB)
      UE->beam_sinr[r->resource_id] = r->SINRx10;
  return true;
}

static bool evaluate_rsrp_report(NR_UE_info_t *UE,
                                 nr_csi_report_t *csi_report,
                                 frame_t frame,
                                 slot_t slot,
                                 const uint8_t *payload,
                                 int *cumul_bits,
                                 NR_CSI_ReportConfig__reportQuantity_PR reportQuantity_type)
{
  /*! As per the spec 38.212 and table:  6.3.1.1.2-12 in a single UCI sequence we can have multiple CSI_report
  * the number of CSI_report will depend on number of CSI resource sets that are configured in CSI-ResourceConfig RRC IE
  * From spec 38.331 from the IE CSI-ResourceConfig for SSB RSRP reporting we can configure only one resource set
  * From spec 38.214 section 5.2.1.2 For periodic and semi-persistent CSI Resource Settings, the number of CSI-RS Resource Sets configured is limited to S=1
  */

  /** from 38.214 sec 5.2.1.4.2
  - if the UE is configured with the higher layer parameter groupBasedBeamReporting set to 'disabled', the UE is
    not required to update measurements for more than 64 CSI-RS and/or SSB resources, and the UE shall report in
    a single report nrofReportedRS (higher layer configured) different CRI or SSBRI for each report setting

  - if the UE is configured with the higher layer parameter groupBasedBeamReporting set to 'enabled', the UE is not
    required to update measurements for more than 64 CSI-RS and/or SSB resources, and the UE shall report in a
    single reporting instance two different CRI or SSBRI for each report setting, where CSI-RS and/or SSB
    resources can be received simultaneously by the UE either with a single spatial domain receive filter, or with
    multiple simultaneous spatial domain receive filter
  */
  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
  RSRP_report_list_t *rsrp_report;
  long **index_list;
  switch (reportQuantity_type) {
    case NR_CSI_ReportConfig__reportQuantity_PR_ssb_Index_RSRP:
      rsrp_report = &sched_ctrl->CSI_report.ssb_rsrp_report;
      index_list = csi_report->SSB_Index_list;
      break;
    case NR_CSI_ReportConfig__reportQuantity_PR_cri_RSRP :
      rsrp_report = &sched_ctrl->CSI_report.csirs_rsrp_report;
      index_list = csi_report->CSI_Index_list;
      break;
    default :
      AssertFatal(false, "Invalid RSRP report type\n");
  }

  rsrp_report->nb = csi_report->CSI_report_bitlen.nb_ssbri_cri;
  int bitlen = csi_report->CSI_report_bitlen.cri_ssbri_bitlen;
  for (RSRP_report_t *i = rsrp_report->r; i < rsrp_report->r + rsrp_report->nb; i++) {
    uint8_t idx_payload = pickandreverse_bits(payload, bitlen, *cumul_bits);
    const int idx = bitlen > 0 ? (idx_payload & ~(~1U << (bitlen - 1))) : 0;
    if (!index_list || idx >= csi_report->nb_resources) {
      LOG_E(NR_MAC, "UE %04x: reported SSBRI/CRI %d out of %d configured resources\n", UE->rnti, idx, csi_report->nb_resources);
      return false;
    }
    i->resource_id = *(index_list[idx]);
    *cumul_bits += bitlen;
  }

  uint8_t curr_payload = pickandreverse_bits(payload, 7, *cumul_bits);
  int rsrp = curr_payload & 0x7f;
  *cumul_bits += 7;
  csi_report->nb_of_csi_ssb_report++;
  bool valid = get_measured_rsrp(rsrp, &rsrp_report->r[0].RSRP);
  LOG_D(NR_MAC, "SSB/CSI-RS index %d RSRP %d\n", rsrp_report->r[0].resource_id, rsrp_report->r[0].RSRP);
  if (!valid) {
    LOG_I(NR_MAC, "UE %04x: reported RSRP out of 5G usable range %d dBm\n", UE->rnti, rsrp_report->r[0].RSRP);
    return true;
  }
  T(T_GNB_MAC_RSRP_MEASUREMENT,
    T_INT(0),
    T_INT(UE->rnti),
    T_INT(frame),
    T_INT(slot),
    T_INT(reportQuantity_type),
    T_INT(rsrp_report->r[0].resource_id),
    T_INT(rsrp_report->r[0].RSRP));

  for (RSRP_report_t *i = rsrp_report->r + 1; i < rsrp_report->r + rsrp_report->nb; i++) {
    curr_payload = pickandreverse_bits(payload, 4, *cumul_bits);
    csi_report->nb_of_csi_ssb_report++;
    i->RSRP = get_diff_rsrp(curr_payload & 0x0f, rsrp_report->r[0].RSRP);
    LOG_D(NR_MAC, "SSB/CSI-RS index %d RSRP %d\n", i->resource_id, i->RSRP);
    *cumul_bits += 4;
    T(T_GNB_MAC_RSRP_MEASUREMENT,
      T_INT(0),
      T_INT(UE->rnti),
      T_INT(frame),
      T_INT(slot),
      T_INT(reportQuantity_type),
      T_INT(i->resource_id),
      T_INT(i->RSRP));
  }

  NR_mac_stats_t *stats = &UE->mac_stats;
  // including ssb rsrp in mac stats
  stats->cumul_rsrp += rsrp_report->r[0].RSRP;
  stats->num_rsrp_meas++;

  for (RSRP_report_t *r = rsrp_report->r; r < rsrp_report->r + rsrp_report->nb; r++)
    if (r->resource_id < MAX_NUM_OF_SSB)
      UE->beam_rsrp[r->resource_id] = r->RSRP;

  if (reportQuantity_type == NR_CSI_ReportConfig__reportQuantity_PR_ssb_Index_RSRP) {
    NR_du_stats_t *du_stats = &UE->pcell->du_stats;
    for (RSRP_report_t *r = rsrp_report->r; r < rsrp_report->r + rsrp_report->nb; r++) {
      const int level = r->RSRP + 157;
      if (r->resource_id >= 0 && r->resource_id < NR_KPM_NB_SSB && level >= 0 && level < NR_KPM_SS_RSRP_NB_LEVELS)
        du_stats->ss_rsrp_ssb_dist[r->resource_id][level]++;
    }
  }
  return true;
}

static void evaluate_cri_report(const uint8_t *payload, uint8_t cri_bitlen, int cumul_bits, NR_UE_sched_ctrl_t *sched_ctrl)
{
  uint8_t temp_cri = pickandreverse_bits(payload, cri_bitlen, cumul_bits);
  sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.cri = temp_cri;
}

static int evaluate_ri_report(const uint8_t *payload,
                              uint8_t ri_bitlen,
                              uint8_t ri_restriction,
                              int cumul_bits,
                              NR_UE_sched_ctrl_t *sched_ctrl)
{
  // with a single allowed rank there is no RI field and the rank is that one
  const uint8_t ri_index = pickandreverse_bits(payload, ri_bitlen, cumul_bits);
  const int ri = nr_ri_from_index(ri_restriction, ri_index);
  if (ri < 0) {
    LOG_E(NR_MAC, "Decoded ri %d does not correspond to any valid value in ri_restriction %d\n", ri_index, ri_restriction);
    return -1;
  }
  sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.ri = ri;
  LOG_D(MAC, "CSI Reported Rank %d\n", ri + 1);
  return ri;
}

static void evaluate_cqi_report(nr_cell_sched_t *cell,
                                const uint8_t *payload,
                                nr_csi_report_t *csi_report,
                                int cumul_bits,
                                int ri,
                                NR_UE_info_t *UE,
                                uint8_t cqi_Table)
{
  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;

  //TODO sub-band CQI report not yet implemented
  int cqi_bitlen = csi_report->csi_meas_bitlen.cqi_bitlen[ri];

  uint8_t temp_cqi = pickandreverse_bits(payload, 4, cumul_bits);

  DevAssert(temp_cqi >= 0 && temp_cqi <= 15);  // binX: value is 0-indexed, so it uses temp_cqi below
  DevAssert(ri >= 0 && ri <= 7);               // binY: value is 0-indexed, so it used ri below
  DevAssert(cqi_Table >= 0 && cqi_Table <= 2); // binZ: value is 0-indexed, so it uses cqi_Table below
  NR_du_stats_t *stats = &cell->du_stats;
  stats->wb_cqi_dist[temp_cqi][ri][cqi_Table] += 1;

  // NR_CSI_ReportConfig__cqi_Table_table1	= 0
  // NR_CSI_ReportConfig__cqi_Table_table2	= 1
  // NR_CSI_ReportConfig__cqi_Table_table3	= 2
  sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.cqi_table = cqi_Table;
  sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.wb_cqi_1tb = temp_cqi;
  LOG_D(MAC,"Wide-band CQI for the first TB %d\n", temp_cqi);
  if (cqi_bitlen > 4) {
    temp_cqi = pickandreverse_bits(payload, 4, cumul_bits);
    sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.wb_cqi_2tb = temp_cqi;
    LOG_D(MAC,"Wide-band CQI for the second TB %d\n", temp_cqi);
  }

  // TODO for wideband case and multiple TB
  const int cqi_idx = sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.wb_cqi_1tb;
  const int mcs_table = UE->current_DL_BWP.mcsTableIdx;
  const int mcs = get_mcs_from_cqi(mcs_table, cqi_Table, cqi_idx);
  const int snrx10 = get_snrx10_from_mcs(mcs_table, mcs, ri+1); // assume all layers were used
  bool force = cell->radio_config.disable_harq; // if no HARQ, link adaptation has only this
  olla_set_snr(&cell->dl_bler, snrx10, &sched_ctrl->dl_olla_stats, force);

  LOG_D(MAC, "Reported CQI %d => MCS %d, SNRx10 %d\n", temp_cqi, mcs, snrx10);
}

static uint8_t evaluate_pmi_report(const uint8_t *payload,
                                   nr_csi_report_t *csi_report,
                                   int cumul_bits,
                                   int ri,
                                   NR_UE_sched_ctrl_t *sched_ctrl)
{
  int x1_bitlen = csi_report->csi_meas_bitlen.pmi_x1_bitlen[ri];
  int x2_bitlen = csi_report->csi_meas_bitlen.pmi_x2_bitlen[ri];

  //in case of 2 port CSI configuration x1 is empty and the information bits are in x2
  int starting_bit = cumul_bits;
  sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.pmi_x1 = pickandreverse_bits(payload, x1_bitlen, starting_bit);
  starting_bit += x1_bitlen;
  sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.pmi_x2 = pickandreverse_bits(payload, x2_bitlen, starting_bit);
  LOG_D(NR_MAC,
        "PMI Report: X1 %d X2 %d\n",
        sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.pmi_x1,
        sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.pmi_x2);

  return x1_bitlen + x2_bitlen;
}

static int evaluate_li_report(const uint8_t *payload,
                              nr_csi_report_t *csi_report,
                              int cumul_bits,
                              uint8_t ri,
                              NR_UE_sched_ctrl_t *sched_ctrl)
{
  int li_bitlen = csi_report->csi_meas_bitlen.li_bitlen[ri];

  if (li_bitlen>0) {
    int temp_li = pickandreverse_bits(payload, li_bitlen, cumul_bits);
    LOG_D(MAC,"LI %d\n",temp_li);
    sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.li = temp_li;
  }
  return li_bitlen;
}

static void skip_zero_padding(int *cumul_bits, nr_csi_report_t *csi_report, uint8_t ri, uint16_t max_bitlen)
{
  // actual number of reported bits depends on the reported rank
  // zero padding bits are added to have a predetermined max bit length to decode

  uint16_t reported_bitlen = csi_report->csi_meas_bitlen.cri_bitlen+
                             csi_report->csi_meas_bitlen.ri_bitlen+
                             csi_report->csi_meas_bitlen.li_bitlen[ri]+
                             csi_report->csi_meas_bitlen.cqi_bitlen[ri]+
                             csi_report->csi_meas_bitlen.pmi_x1_bitlen[ri]+
                             csi_report->csi_meas_bitlen.pmi_x2_bitlen[ri];

  *cumul_bits+=(max_bitlen-reported_bitlen);
}

static void extract_pucch_csi_report(NR_CSI_MeasConfig_t *csi_MeasConfig,
                                     const nfapi_nr_uci_pucch_pdu_format_2_3_4_t *uci_pdu,
                                     frame_t frame,
                                     slot_t slot,
                                     NR_UE_info_t *UE,
                                     gNB_MAC_INST *nrmac,
                                     nr_cell_sched_t *cell)
{
  /** From Table 6.3.1.1.2-3: RI, LI, CQI, and CRI of codebookType=typeI-SinglePanel */
  const uint8_t *payload = uci_pdu->csi_part1.csi_part1_payload;
  uint16_t bitlen = uci_pdu->csi_part1.csi_part1_bit_len;
  NR_CSI_ReportConfig__reportQuantity_PR reportQuantity_type = NR_CSI_ReportConfig__reportQuantity_PR_NOTHING;
  NR_CSI_ReportConfig__ext2__reportQuantity_r16_PR reportQuantity_type_r16 =
      NR_CSI_ReportConfig__ext2__reportQuantity_r16_PR_NOTHING;
  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
  NR_UE_DL_BWP_t *dl_bwp = &UE->current_DL_BWP;
  const int n_slots_frame = cell->frame_structure.numb_slots_frame;
  int cumul_bits = 0;
  int r_index = 0;
  int new_bf_index = -1;
  bool valid = true;
  for (int id = 0; id < csi_MeasConfig->csi_ReportConfigToAddModList->list.count; id++) {
    const NR_CSI_ReportConfig_t *csirep = csi_MeasConfig->csi_ReportConfigToAddModList->list.array[id];
    if (csirep->reportConfigType.present != NR_CSI_ReportConfig__reportConfigType_PR_periodic)
      continue;
    nr_csi_report_t *csi_report = &UE->csi_report_template[id];
    csi_report->nb_of_csi_ssb_report = 0;
    uint8_t cri_bitlen = 0;
    uint8_t ri_bitlen = 0;
    uint8_t li_bitlen = 0;
    uint8_t pmi_bitlen = 0;
    uint8_t cqi_table = (dl_bwp->dci_format == NR_DL_DCI_FORMAT_1_1 && csirep->cqi_Table) ? *csirep->cqi_Table : NR_CSI_ReportConfig__cqi_Table_table1;
    const NR_PUCCH_CSI_Resource_t *pucchcsires = csirep->reportConfigType.choice.periodic->pucch_CSI_ResourceList.list.array[0];
    if(pucchcsires->uplinkBandwidthPartId > 1) {
      LOG_E(NR_MAC, "Invalid PUCCH BWP ID %ld, we only configure BWP up to 1\n", pucchcsires->uplinkBandwidthPartId);
      continue;
    }
    int period, offset;
    csi_period_offset(csirep, NULL, &period, &offset);
    // verify if report with current id has been scheduled for this frame and slot
    if (is_periodic_occasion(frame, slot, n_slots_frame, period, offset)) {
      reportQuantity_type = csi_report->reportQuantity_type;
      reportQuantity_type_r16 = csi_report->reportQuantity_type_r16;
      LOG_D(MAC, "SFN/SF:%d/%d reportQuantity type = %d, type_r16 = %d\n", frame, slot, reportQuantity_type, reportQuantity_type_r16);
      if (reportQuantity_type_r16 == NR_CSI_ReportConfig__ext2__reportQuantity_r16_PR_cri_SINR_r16
          || reportQuantity_type_r16 == NR_CSI_ReportConfig__ext2__reportQuantity_r16_PR_ssb_Index_SINR_r16) {
        valid = evaluate_sinr_report(cell, UE, &UE->csi_report_template[id], payload, &cumul_bits, reportQuantity_type_r16);
      } else {
        // phy-test has hardcoded allocation, so no use to handle CSI reports except RSRP
        if (get_softmodem_params()->phy_test
            && reportQuantity_type != NR_CSI_ReportConfig__reportQuantity_PR_ssb_Index_RSRP
            && reportQuantity_type != NR_CSI_ReportConfig__reportQuantity_PR_cri_RSRP)
          continue;
        switch (reportQuantity_type) {
          case NR_CSI_ReportConfig__reportQuantity_PR_cri_RSRP:
            valid = evaluate_rsrp_report(UE, &UE->csi_report_template[id], frame, slot, payload, &cumul_bits, reportQuantity_type);
            break;
          case NR_CSI_ReportConfig__reportQuantity_PR_ssb_Index_RSRP:
            valid = evaluate_rsrp_report(UE, &UE->csi_report_template[id], frame, slot, payload, &cumul_bits, reportQuantity_type);
            if (valid)
              new_bf_index = beam_selection_procedures(cell, UE);
            break;
          case NR_CSI_ReportConfig__reportQuantity_PR_cri_RI_CQI:
            sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.print_report = true;
            cri_bitlen = csi_report->csi_meas_bitlen.cri_bitlen;
            if (cri_bitlen)
              evaluate_cri_report(payload, cri_bitlen, cumul_bits, sched_ctrl);
            cumul_bits += cri_bitlen;
            ri_bitlen = csi_report->csi_meas_bitlen.ri_bitlen;
            r_index = evaluate_ri_report(payload, ri_bitlen, csi_report->csi_meas_bitlen.ri_restriction, cumul_bits, sched_ctrl);
            if (r_index < 0) {
              valid = false;
              break;
            }
            cumul_bits += ri_bitlen;
            if (ri_bitlen)
              skip_zero_padding(&cumul_bits, csi_report, r_index, bitlen);
            evaluate_cqi_report(cell, payload, csi_report, cumul_bits, r_index, UE, cqi_table);
            break;
          case NR_CSI_ReportConfig__reportQuantity_PR_cri_RI_PMI_CQI:
            sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.print_report = true;
            cri_bitlen = csi_report->csi_meas_bitlen.cri_bitlen;
            if (cri_bitlen)
              evaluate_cri_report(payload, cri_bitlen, cumul_bits, sched_ctrl);
            cumul_bits += cri_bitlen;
            ri_bitlen = csi_report->csi_meas_bitlen.ri_bitlen;
            r_index = evaluate_ri_report(payload, ri_bitlen, csi_report->csi_meas_bitlen.ri_restriction, cumul_bits, sched_ctrl);
            if (r_index < 0) {
              valid = false;
              break;
            }
            cumul_bits += ri_bitlen;
            skip_zero_padding(&cumul_bits, csi_report, r_index, bitlen);
            pmi_bitlen = evaluate_pmi_report(payload, csi_report, cumul_bits, r_index, sched_ctrl);
            sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.csi_report_id = id;
            cumul_bits += pmi_bitlen;
            evaluate_cqi_report(cell, payload, csi_report, cumul_bits, r_index, UE, cqi_table);
            break;
          case NR_CSI_ReportConfig__reportQuantity_PR_cri_RI_LI_PMI_CQI:
            sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.print_report = true;
            cri_bitlen = csi_report->csi_meas_bitlen.cri_bitlen;
            if (cri_bitlen)
              evaluate_cri_report(payload, cri_bitlen, cumul_bits, sched_ctrl);
            cumul_bits += cri_bitlen;
            ri_bitlen = csi_report->csi_meas_bitlen.ri_bitlen;
            r_index = evaluate_ri_report(payload, ri_bitlen, csi_report->csi_meas_bitlen.ri_restriction, cumul_bits, sched_ctrl);
            if (r_index < 0) {
              valid = false;
              break;
            }
            cumul_bits += ri_bitlen;
            li_bitlen = evaluate_li_report(payload, csi_report, cumul_bits, r_index, sched_ctrl);
            cumul_bits += li_bitlen;
            skip_zero_padding(&cumul_bits, csi_report, r_index, bitlen);
            pmi_bitlen = evaluate_pmi_report(payload, csi_report, cumul_bits, r_index, sched_ctrl);
            sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.csi_report_id = id;
            cumul_bits += pmi_bitlen;
            evaluate_cqi_report(cell, payload, csi_report, cumul_bits, r_index, UE, cqi_table);
            break;
          default:
            AssertFatal(1 == 0, "Invalid or not supported CSI measurement report\n");
        }
      }
      /* the rest of the payload cannot be trusted after an invalid field */
      if (!valid)
        break;
    }
  }
  // Trigger RRCReconfiguration. Need to be out of the for loop as it may modify csi_MeasConfig
  // with SRS-AoA beam selection on, only the AoA path switches beams (see config_aoa_beams())
  if (new_bf_index != -1 && cell->radio_config.aoa.nb_beams == 0)
    beam_switching_procedure(nrmac, cell, UE, new_bf_index);
}

typedef struct {
  int pri;
  nr_csi_report_t *rep;
  NR_CSI_ReportConfig_t *config;
} csi_report_pri_t;

static int cmp_csi_report_pri(const void *a, const void *b)
{
  const csi_report_pri_t *ra = a;
  const csi_report_pri_t *rb = b;
  // lower Pri value = higher priority (38.214 5.2.5)
  return (ra->pri > rb->pri) - (ra->pri < rb->pri);
}

static void extract_pusch_csi1_report(gNB_MAC_INST *nrmac,
                                      nr_cell_sched_t *cell,
                                      const nfapi_nr_csi_part1_pdu_t *csi1_pdu,
                                      NR_UE_info_t *UE,
                                      int frame,
                                      int slot)
{
  const NR_CSI_MeasConfig_t *csi_MeasConfig = UE->sc_info.csi_MeasConfig;
  if (!csi_MeasConfig
      || !csi_MeasConfig->csi_ReportConfigToAddModList
      || !csi_MeasConfig->aperiodicTriggerStateList
      || !csi_MeasConfig->aperiodicTriggerStateList->choice.setup) {
    LOG_E(NR_MAC, "Cannot extract CSI part 1 report, no configuration available\n");
    return;
  }
  const NR_CSI_AperiodicTriggerStateList_t *trig_list = csi_MeasConfig->aperiodicTriggerStateList->choice.setup;
  // TODO for multiple trigger states configured, the gNB needs to keep track of the one being scheduled
  AssertFatal(trig_list->list.count == 1, "Cannot handle more than 1 aperiodic trigger state\n");
  NR_CSI_AperiodicTriggerState_t *trig_state = trig_list->list.array[0];
  int num = trig_state->associatedReportConfigInfoList.list.count;
  csi_report_pri_t reps[num];
  int n_found = 0;
  for (int j = 0; j < num; j++) {
    NR_CSI_ReportConfigId_t reportConfigId = trig_state->associatedReportConfigInfoList.list.array[j]->reportConfigId;
    for (int i = 0; i < csi_MeasConfig->csi_ReportConfigToAddModList->list.count; i++) {
      NR_CSI_ReportConfig_t *csirep = csi_MeasConfig->csi_ReportConfigToAddModList->list.array[i];
      if (csirep->reportConfigType.present != NR_CSI_ReportConfig__reportConfigType_PR_aperiodic
          || csirep->reportConfigId != reportConfigId)
        continue;
      nr_csi_report_t *csi_report = &UE->csi_report_template[i];
      // priority rules for CSI report in 5.2.5 of 214 (only considering aperiodic reports and single serviing cell)
      int k = (csi_report->reportQuantity_type_r16 == NR_CSI_ReportConfig__ext2__reportQuantity_r16_PR_cri_SINR_r16
              || csi_report->reportQuantity_type_r16 == NR_CSI_ReportConfig__ext2__reportQuantity_r16_PR_ssb_Index_SINR_r16
              || csi_report->reportQuantity_type == NR_CSI_ReportConfig__reportQuantity_PR_cri_RSRP
              || csi_report->reportQuantity_type == NR_CSI_ReportConfig__reportQuantity_PR_ssb_Index_RSRP)
              ? 0 : 1;
      reps[n_found].pri = k * 48 + reportConfigId; // 48 is maxNrofCSI-ReportConfigurations
      reps[n_found].rep = csi_report;
      reps[n_found].config = csirep;
      n_found++;
    }
  }
  qsort(reps, n_found, sizeof(reps[0]), cmp_csi_report_pri);

  int new_bf_index = -1;
  int cumul_bits = 0;
  bool valid;
  const uint8_t *payload = csi1_pdu->csi_part1_payload;
  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
  NR_UE_DL_BWP_t *dl_bwp = &UE->current_DL_BWP;
  for (int n = 0; n < n_found; n++) {
    nr_csi_report_t *csi_report = reps[n].rep;
    NR_CSI_ReportConfig__reportQuantity_PR type = csi_report->reportQuantity_type;
    NR_CSI_ReportConfig__ext2__reportQuantity_r16_PR type_r16 = csi_report->reportQuantity_type_r16;
    if (type_r16 == NR_CSI_ReportConfig__ext2__reportQuantity_r16_PR_cri_SINR_r16
        || type_r16 == NR_CSI_ReportConfig__ext2__reportQuantity_r16_PR_ssb_Index_SINR_r16) {
      valid = evaluate_sinr_report(cell, UE, csi_report, payload, &cumul_bits, type_r16);
    } else {
      // phy-test has hardcoded allocation, so no use to handle CSI reports except RSRP
      if (get_softmodem_params()->phy_test
          && type != NR_CSI_ReportConfig__reportQuantity_PR_ssb_Index_RSRP
          && type != NR_CSI_ReportConfig__reportQuantity_PR_cri_RSRP)
        continue;
      switch (type) {
        case NR_CSI_ReportConfig__reportQuantity_PR_cri_RSRP:
          valid = evaluate_rsrp_report(UE, csi_report, frame, slot, payload, &cumul_bits, type);
          break;
        case NR_CSI_ReportConfig__reportQuantity_PR_ssb_Index_RSRP:
          valid = evaluate_rsrp_report(UE, csi_report, frame, slot, payload, &cumul_bits, type);
          if (valid)
            new_bf_index = beam_selection_procedures(cell, UE);
          break;
        case NR_CSI_ReportConfig__reportQuantity_PR_cri_RI_PMI_CQI:
          // CRI, RI and CQI for the first TB only in part 1
          sched_ctrl->CSI_report.cri_ri_li_pmi_cqi_report.print_report = true;
          int cri_bitlen = csi_report->csi_meas_bitlen.cri_bitlen;
          if (cri_bitlen)
            evaluate_cri_report(payload, cri_bitlen, cumul_bits, sched_ctrl);
          cumul_bits += cri_bitlen;
          int ri_bitlen = csi_report->csi_meas_bitlen.ri_bitlen;
          int r_index = 0;
          if (ri_bitlen)
            r_index = evaluate_ri_report(payload, ri_bitlen, csi_report->csi_meas_bitlen.ri_restriction, cumul_bits, sched_ctrl);
          if (r_index < 0) {
            valid = false;
            break;
          }
          cumul_bits += ri_bitlen;
          int cqi_table = (dl_bwp->dci_format == NR_DL_DCI_FORMAT_1_1 && reps[n].config->cqi_Table) ?
                          *reps[n].config->cqi_Table :
                          NR_CSI_ReportConfig__cqi_Table_table1;
          evaluate_cqi_report(cell, payload, csi_report, cumul_bits, r_index, UE, cqi_table);
          break;
        default:
          AssertFatal(false, "Not supported CSI measurement report\n");
      }
    }
    /* the rest of the payload cannot be trusted after an invalid field */
    if (!valid)
      break;
  }
  // Trigger RRCReconfiguration. Need to be out of the for loop as it may modify csi_MeasConfig
  // with SRS-AoA beam selection on, only the AoA path switches beams (see config_aoa_beams())
  if (new_bf_index != -1 && cell->radio_config.aoa.nb_beams == 0)
    beam_switching_procedure(nrmac, cell, UE, new_bf_index);
}

static NR_UE_harq_t *find_harq(nr_cell_sched_t *cell, frame_t frame, slot_t slot, NR_UE_info_t *UE, int harq_round_max)
{
  /* In case of realtime problems: we can only identify a HARQ process by
   * timing. If the HARQ process's feedback_frame/feedback_slot is not the one we
   * expected, we assume that processing has been aborted and we need to
   * skip this HARQ process, which is what happens in the loop below.
   * Similarly, we might be "in advance", in which case we need to skip
   * this result. */
  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
  int8_t pid = sched_ctrl->feedback_dl_harq.head;
  if (pid < 0)
    return NULL;
  NR_UE_harq_t *harq = &sched_ctrl->harq_processes[pid];
  /* old feedbacks we missed: mark for retransmission */
  while ((harq->feedback_frame - frame + 1024 ) % 1024 > 512 // harq->feedback_frame < frame, distance of 512 is boundary to decide if feedback_frame is in the past or future
         || (harq->feedback_frame == frame && harq->feedback_slot < slot)) {
    LOG_W(NR_MAC,
          "UE %04x expected HARQ pid %d feedback at %4d.%2d, but is at %4d.%2d instead (HARQ feedback is in the past)\n",
          UE->rnti,
          pid,
          harq->feedback_frame,
          harq->feedback_slot,
          frame,
          slot);
    id_list_pop_front(&sched_ctrl->feedback_dl_harq);
    handle_dl_harq(cell, UE, pid, false, harq_round_max);
    pid = sched_ctrl->feedback_dl_harq.head;
    if (pid < 0)
      return NULL;
    harq = &sched_ctrl->harq_processes[pid];
  }
  /* feedbacks that we wait for in the future: don't do anything */
  if ((frame - harq->feedback_frame + 1024 ) % 1024 > 512 // harq->feedback_frame > frame, distance of 512 is boundary to decide if feedback_frame is in the past or future
      || (harq->feedback_frame == frame && harq->feedback_slot > slot)) {

    LOG_W(NR_MAC,
          "UE %04x expected HARQ pid %d feedback at %4d.%2d, but is at %4d.%2d instead (HARQ feedback is in the future)\n",
          UE->rnti,
          pid,
          harq->feedback_frame,
          harq->feedback_slot,
          frame,
          slot);
    return NULL;
  }
  return harq;
}

/* Record a received SR in the scheduler's count of pending UL grant requests. */
static void nr_mac_sr_received(NR_UE_info_t *UE, nr_cell_sched_t *cell)
{
  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
  /* saturate: a UE starved past 255 SRs would wrap back to lowest priority */
  if (sched_ctrl->sr_cnt < UINT8_MAX)
    sched_ctrl->sr_cnt++;
  /* Recovery can also set the count, so reaching the threshold here does not establish UE fallback. */
  int trans_max = cell->radio_config.timer_config.sr_TransMax;
  if (trans_max > 0 && sched_ctrl->sr_cnt == trans_max)
    LOG_W(NR_MAC, "UE %04x: UL grant request count reached configured sr_TransMax %d\n", UE->rnti, trans_max);
}

static bool process_harq(nr_cell_sched_t *cell, NR_UE_info_t *UE, frame_t frame, slot_t slot, bool success)
{
  NR_UE_harq_t *harq = find_harq(cell, frame, slot, UE, cell->dl_bler.harq_round_max);
  if (!harq) {
    LOG_E(NR_MAC, "UE %04x: Could not find a HARQ process at %4d.%2d!\n", UE->rnti, frame, slot);
    return false;
  }
  DevAssert(harq->is_waiting);
  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
  const int8_t pid = sched_ctrl->feedback_dl_harq.head;
  id_list_pop_front(&sched_ctrl->feedback_dl_harq);
  // TCI state switch occurs at the first slot that is after slot n_+ T_HARQ + 3N_sf_slot (8.10.3 of 38.133)
  if (success && harq->start_tci_timer) {
    int slots = 3 * cell->frame_structure.numb_slots_frame / 10;
    nr_timer_setup(&sched_ctrl->tci_beam_switch, slots, 1);
    nr_timer_start(&sched_ctrl->tci_beam_switch);
    harq->start_tci_timer = false;
  }
  handle_dl_harq(cell, UE, pid, success, cell->dl_bler.harq_round_max);
  return true;
}

void handle_nr_uci_pucch_0_1(gNB_MAC_INST *nrmac,
                             nr_cell_sched_t *cell,
                             frame_t frame,
                             slot_t slot,
                             const nfapi_nr_uci_pucch_pdu_format_0_1_t *uci_01)
{
  NR_UE_info_t *UE = find_connected_nr_ue(&nrmac->UE_info, uci_01->rnti);
  bool is_ra = false;
  if (!UE) {
    UE = find_ra_ue(&nrmac->UE_info, uci_01->rnti);
    if (UE)
      is_ra = true;
    else {
      LOG_E(NR_MAC, "Unknown RNTI %04x in PUCCH UCI\n", uci_01->rnti);
      return;
    }
  }
  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
  if (((uci_01->pduBitmap >> 1) & 0x01)) {
    // iterate over received harq bits
    for (int harq_bit = 0; harq_bit < uci_01->harq.num_harq; harq_bit++) {
      const uint8_t harq_value = uci_01->harq.harq_list[harq_bit].harq_value;
      const uint8_t harq_confidence = uci_01->harq.harq_confidence_level;
      LOG_D(NR_MAC,"%4d.%2d bit %d pid %d ack/nack %d\n",frame, slot, harq_bit, sched_ctrl->feedback_dl_harq.head, harq_value);
      nr_mac_update_pdcch_closed_loop_adjust(sched_ctrl, harq_confidence != 0);
      bool success = harq_value == 0 && harq_confidence == 0;
      if (!process_harq(cell, UE, frame, slot, success))
        break;
      if (is_ra) {
        bool ue_rejected = nr_check_Msg4_MsgB_Ack(nrmac, cell, frame, slot, UE, success);
        if (ue_rejected) {
          return;
        }
      }
      if (harq_confidence == 1) {
        UE->mac_stats.pucch0_DTX++;
        // DTX for each _bit_, but maybe once for PUCCH is enough? not sure
        nr_mac_signal_dtx(&sched_ctrl->pucch_pc);
      }
    }

    // tpc (power control) only if we received AckNack
    if (uci_01->harq.harq_confidence_level == 0 && uci_01->ul_cqi != 0xff) {
      int pucch_snrx10 = uci_01->ul_cqi * 5 - 640;
      nr_mac_pc_snr(&sched_ctrl->pucch_pc, pucch_snrx10, uci_01->rssi);

      T(T_GNB_MAC_PUCCH_POWER_CONTROL,
        T_INT(uci_01->rnti),
        T_INT(frame),
        T_INT(slot),
        T_INT(pucch_snrx10),
        T_INT(1),
        T_INT(uci_01->rssi));
    }
  }

  // check scheduling request result, confidence_level == 0 is good
  if (uci_01->pduBitmap & 0x1) {
    if (uci_01->sr.sr_indication && uci_01->sr.sr_confidence_level == 0 && uci_01->ul_cqi >= 148) {
      // SR detected with SNR >= 10dB
      nr_mac_sr_received(UE, cell);
      LOG_D(NR_MAC, "SR UE %04x ul_cqi %d\n", uci_01->rnti, uci_01->ul_cqi);
    }

  }
}

void handle_nr_uci_pucch_2_3_4(gNB_MAC_INST *nrmac,
                               nr_cell_sched_t *cell,
                               frame_t frame,
                               slot_t slot,
                               const nfapi_nr_uci_pucch_pdu_format_2_3_4_t *uci_234)
{
  NR_UE_info_t *UE = find_connected_nr_ue(&nrmac->UE_info, uci_234->rnti);
  if (!UE) {
    LOG_E(NR_MAC, "Unknown RNTI %04x in PUCCH UCI\n", uci_234->rnti);
    return;
  }

  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;

  // tpc (power control)
  // TODO PUCCH2 SNR computation is not correct -> ignore the following
  if (uci_234->ul_cqi != 0xff) {
    int pucch_snrx10 = uci_234->ul_cqi * 5 - 640;
    nr_mac_pc_snr(&sched_ctrl->pucch_pc, pucch_snrx10, uci_234->rssi);

    T(T_GNB_MAC_PUCCH_POWER_CONTROL,
      T_INT(uci_234->rnti),
      T_INT(frame),
      T_INT(slot),
      T_INT(pucch_snrx10),
      T_INT(1),
      T_INT(uci_234->rssi));
  }

  if (uci_234->pduBitmap & 0x1) {
    if (uci_234->sr.sr_payload[0])
      nr_mac_sr_received(UE, cell);
  }

  if ((uci_234->pduBitmap >> 1) & 0x01) {
    // iterate over received harq bits
    for (int harq_bit = 0; harq_bit < uci_234->harq.harq_bit_len; harq_bit++) {
      int rev_bit = uci_234->harq.harq_bit_len - 1 - harq_bit;
      const int acknack = ((uci_234->harq.harq_payload[rev_bit >> 3]) >> (rev_bit & 7)) & 0x01;
      LOG_D(NR_MAC,"%4d.%2d bit %d pid %d ack/nack %d\n",frame, slot, harq_bit, sched_ctrl->feedback_dl_harq.head, acknack);
      // TCI state switch occurs at the first slot that is after slot n_+ T_HARQ + 3N_sf_slot (8.10.3 of 38.133)
      bool success = uci_234->harq.harq_crc != 1 && acknack;
      if (!process_harq(cell, UE, frame, slot, success))
        break;
    }
  }
  if ((uci_234->pduBitmap >> 2) & 0x01) {
    LOG_D(NR_MAC, "CSI CRC %d\n", uci_234->csi_part1.csi_part1_crc);
    if (uci_234->csi_part1.csi_part1_crc != 1) {
      NR_CSI_MeasConfig_t *csi_MeasConfig = UE->sc_info.csi_MeasConfig;
      if (csi_MeasConfig != NULL) {
        // API to parse the csi report and store it into sched_ctrl
        extract_pucch_csi_report(csi_MeasConfig, uci_234, frame, slot, UE, nrmac, cell);
      }
    }
  }
  if ((uci_234->pduBitmap >> 3) & 0x01) {
    //@TODO:Handle CSI Report 2
  }
}

void handle_nr_uci_pusch(gNB_MAC_INST *nrmac, nr_cell_sched_t *cell, frame_t frame, slot_t slot, const nfapi_nr_uci_pusch_pdu_t *pusch_pdu)
{
  NR_UE_info_t *UE = find_connected_nr_ue(&nrmac->UE_info, pusch_pdu->rnti);
  if (!UE) {
    LOG_E(NR_MAC, "Unknown RNTI %04x in PUSCH UCI\n", pusch_pdu->rnti);
    return;
  }
  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
  if (IS_BIT_SET(pusch_pdu->pduBitmap, 1)) {
    const nfapi_nr_harq_pdu_2_3_4_t *harq_pdu = &pusch_pdu->harq;
    for (int harq_bit = 0; harq_bit < harq_pdu->harq_bit_len; harq_bit++) {
      int rev_bit = harq_pdu->harq_bit_len - 1 - harq_bit;
      const int acknack = ((harq_pdu->harq_payload[rev_bit >> 3]) >> (rev_bit & 7)) & 0x01;
      LOG_D(NR_MAC,"%4d.%2d bit %d pid %d ack/nack %d\n", frame, slot, harq_bit, sched_ctrl->feedback_dl_harq.head, acknack);
      bool success = harq_pdu->harq_crc != 1 && acknack;
      if (!process_harq(cell, UE, frame, slot, success))
        break;
    }
  }
  if (IS_BIT_SET(pusch_pdu->pduBitmap, 2)) {
    const nfapi_nr_csi_part1_pdu_t *csi1_pdu = &pusch_pdu->csi_part1;
    LOG_D(NR_MAC, "CSI part 1 CRC %d\n", csi1_pdu->csi_part1_crc);
    if (csi1_pdu->csi_part1_crc != 1)
      extract_pusch_csi1_report(nrmac, cell, csi1_pdu, UE, frame, slot);
  }
  if (IS_BIT_SET(pusch_pdu->pduBitmap, 3)) {
    const nfapi_nr_csi_part2_pdu_t *csi2_pdu = &pusch_pdu->csi_part2;
    LOG_D(NR_MAC, "CSI part 2 CRC %d\n", csi2_pdu->csi_part2_crc);
    AssertFatal(false, "Handling of CSI part 2 not yet supported\n");
  }
}

static bool test_pucch0_vrb_occupation(const NR_PUCCH_Resource_t *resource,
                                       uint16_t *vrb_map_UL,
                                       const int bwp_start,
                                       const int bwp_size)
{
  if (!resource)
    return false;
  DevAssert(resource->format.present == NR_PUCCH_Resource__format_PR_format0);
  // We assume initial cyclic shift is always 0 so different pucch resources can't overlap
  // verifying occupation of PRBs for ACK/NACK on dedicated pucch
  for (int l = 0; l < resource->format.choice.format0->nrofSymbols; l++) {
    uint16_t symb = SL_to_bitmap(resource->format.choice.format0->startingSymbolIndex + l, 1);
    int prb = (l == 1 && resource->secondHopPRB) ? *resource->secondHopPRB : resource->startingPRB;
    AssertFatal(prb < bwp_size, "PUCCH0 PRB %d\n exceeds BWP size %d\n", prb, bwp_size);
    if ((vrb_map_UL[bwp_start + prb] & symb) != 0) {
      return false;
      break;
    }
  }
  return true;
}

static void set_pucch_allocation(const NR_PUCCH_Resource_t *resource, NR_sched_pucch_t *pucch, int resource_ind, int id)
{
  pucch->second_hop_prb = resource->secondHopPRB != NULL ?  *resource->secondHopPRB : 0;
  if (resource->format.present == NR_PUCCH_Resource__format_PR_format0) {
    pucch->nr_of_symb = resource->format.choice.format0->nrofSymbols;
    pucch->start_symb = resource->format.choice.format0->startingSymbolIndex;
  } else if (resource->format.present == NR_PUCCH_Resource__format_PR_format2) {
    pucch->nr_of_symb = resource->format.choice.format2->nrofSymbols;
    pucch->start_symb = resource->format.choice.format2->startingSymbolIndex;
  } else
    AssertFatal(false, "PUCCH format not yet supported\n");
  pucch->prb_start = resource->startingPRB;
  pucch->resource_indicator = resource_ind;
  pucch->resource_id = id;
}

static bool find_pucch_allocation(const NR_UE_UL_BWP_t *ul_bwp,
                                  uint16_t *vrb_map_UL,
                                  const int r_pucch,
                                  const int bwp_start,
                                  const int bwp_size,
                                  NR_sched_pucch_t *pucch,
                                  bool is_short_pucch)
{
  if (r_pucch < 0) {
    NR_PUCCH_Config_t *pucch_Config = ul_bwp->pucch_Config;
    // PUCCH resource set for F0 or 1 is the one with index 0
    DevAssert(pucch_Config->resourceSetToAddModList);
    int set_index = is_short_pucch ? 0 : 1;
    const NR_PUCCH_ResourceSet_t *pucchresset = pucch_Config->resourceSetToAddModList->list.array[set_index];
    for (int i = 0; i < pucchresset->resourceList.list.count; i++) {
      NR_PUCCH_ResourceId_t *resource_id = pucchresset->resourceList.list.array[i];
      NR_PUCCH_Resource_t *resource = get_pucch_resource(pucch_Config, resource_id);
      bool valid_allocation = false;
      if (is_short_pucch && test_pucch0_vrb_occupation(resource, vrb_map_UL, bwp_start, bwp_size))
        valid_allocation = true;
      if (!is_short_pucch && test_pucch23_vrb_occupation(resource, vrb_map_UL, bwp_start))
        valid_allocation = true;
      if (valid_allocation) {
        set_pucch_allocation(resource, pucch, i, *resource_id);
        return true; // we found a valid occasion (otherwise we try with the following one)
      }
    }
    return false; // we couldn't find any valid occasion
  } else {
    int rsetindex = *ul_bwp->pucch_ConfigCommon->pucch_ResourceCommon;
    set_r_pucch_parms(rsetindex,
                      r_pucch,
                      bwp_size,
                      &pucch->prb_start,
                      &pucch->second_hop_prb,
                      &pucch->nr_of_symb,
                      &pucch->start_symb);
    return true;
  }
}

static void set_pucch0_vrb_occupation(const NR_sched_pucch_t *pucch, uint16_t *vrb_map_UL, const int bwp_start)
{
  for (int l = 0; l < pucch->nr_of_symb; l++) {
    uint16_t symb = SL_to_bitmap(pucch->start_symb + l, 1);
    int prb;
    if (l == 1 && pucch->second_hop_prb != 0)
      prb = pucch->second_hop_prb;
    else
      prb = pucch->prb_start;
    vrb_map_UL[bwp_start + prb] |= symb;
  }
}

static bool check_bits_vs_coderate_limit(NR_PUCCH_Config_t *pucch_Config, int O_uci, int resource_id)
{
  AssertFatal(pucch_Config->resourceToAddModList != NULL, "PUCCH resourceToAddModList is null\n");
  int n_list = pucch_Config->resourceToAddModList->list.count;
  AssertFatal(n_list > 0, "PUCCH resourceToAddModList is empty\n");

  // going through the list of PUCCH resources to find the one indexed by resource_id
  for (int i = 0; i < n_list; i++) {
    NR_PUCCH_Resource_t *pucchres = pucch_Config->resourceToAddModList->list.array[i];
    if (pucchres->pucch_ResourceId == resource_id) {
      NR_PUCCH_MaxCodeRate_t *maxCodeRate = NULL;
      int nb_symbols = 0;
      int prbs = 0;
      int n_re_ctrl = 0;
      int Qm = 0;
      switch (pucchres->format.present) {
        case NR_PUCCH_Resource__format_PR_format2:
          prbs = pucchres->format.choice.format2->nrofPRBs;
          maxCodeRate = pucch_Config->format2->choice.setup->maxCodeRate;
          nb_symbols = pucchres->format.choice.format2->nrofSymbols;
          n_re_ctrl = 8;
          Qm = 2;
          break;
        case NR_PUCCH_Resource__format_PR_format3:
          prbs = pucchres->format.choice.format3->nrofPRBs;
          maxCodeRate = pucch_Config->format3->choice.setup->maxCodeRate;
          int f3_dmrs_symbols = get_f3_dmrs_symbols(pucchres, pucch_Config);
          nb_symbols = pucchres->format.choice.format3->nrofSymbols - f3_dmrs_symbols;
          n_re_ctrl = 12;
          Qm = pucch_Config->format3 ? (pucch_Config->format3->choice.setup->pi2BPSK ? 1 : 2) : 2;
          break;
        default:
          AssertFatal(false, "PUCCH format %d not handled\n", pucchres->format.present);
      }
      int O_crc = compute_pucch_crc_size(O_uci);
      int O_tot = O_uci + O_crc;
      float r = get_max_code_rate(maxCodeRate);
      return (O_tot <= (prbs * n_re_ctrl * nb_symbols * Qm * r));
    }
  }
  AssertFatal(false, "No PUCCH resource found\n");
}

static int get_pdsch_to_harq_feedback(NR_PUCCH_Config_t *pucch_Config, nr_dci_format_t dci_format, uint8_t *pdsch_to_harq_feedback)
{
  /* already mutex protected: held in nr_acknack_scheduling() */
  if (dci_format == NR_DL_DCI_FORMAT_1_0) {
    for (int i = 0; i < 8; i++)
      pdsch_to_harq_feedback[i] = i + 1;
    return 8;
  } else {
    AssertFatal(pucch_Config != NULL && pucch_Config->dl_DataToUL_ACK != NULL,"dl_DataToUL_ACK shouldn't be null here\n");
    for (int i = 0; i < pucch_Config->dl_DataToUL_ACK->list.count; i++) {
      pdsch_to_harq_feedback[i] = *pucch_Config->dl_DataToUL_ACK->list.array[i];
    }
    return pucch_Config->dl_DataToUL_ACK->list.count;
  }
}

// this function returns an index to NR_sched_pucch structure
// if the function returns -1 it was not possible to schedule acknack
int nr_acknack_scheduling(nr_cell_sched_t *cell,
                          NR_UE_info_t *UE,
                          frame_t frame,
                          slot_t slot,
                          int ue_beam,
                          int r_pucch,
                          int is_common)
{
  /* we assume that this function is mutex-protected from outside. Since it is
   * called often, don't try to lock every time */
  const NR_ServingCellConfigCommon_t *scc = cell->common_channels.ServingCellConfigCommon;
  const int NTN_gNB_Koffset = get_NTN_Koffset(scc);
  const int minfbtime = cell->radio_config.min_k1 + NTN_gNB_Koffset;
  const NR_UE_UL_BWP_t *ul_bwp = &UE->current_UL_BWP;
  const frame_structure_t *fs = &cell->frame_structure;
  const int n_slots_frame = fs->numb_slots_frame;
  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
  NR_PUCCH_Config_t *pucch_Config = ul_bwp->pucch_Config;
  const int bwp_start = ul_bwp->BWPStart;
  const int bwp_size = ul_bwp->BWPSize;

  nr_dci_format_t dci_format = NR_DL_DCI_FORMAT_1_0;
  if(is_common == 0)
   dci_format = UE->current_DL_BWP.dci_format;
  uint8_t pdsch_to_harq_feedback[8];
  int fb_size = get_pdsch_to_harq_feedback(pucch_Config, dci_format, pdsch_to_harq_feedback);
  for (int f = 0; f < fb_size; f++) {
    // can't schedule ACKNACK before minimum feedback time
    if((pdsch_to_harq_feedback[f] + NTN_gNB_Koffset) < minfbtime)
      continue;
    const fsn_t frame_slot = get_fb_frame_slot(frame, slot, pdsch_to_harq_feedback[f], n_slots_frame, NTN_gNB_Koffset);
    // check if the slot is UL
    if (fs->frame_type == TDD) {
      int mod_slot = get_slot_idx_in_period(frame_slot.s, fs);
      if (!is_ul_slot(mod_slot, fs))
        continue;
      const tdd_period_config_t *pc = &fs->period_cfg;
      if (r_pucch >= 0 && is_mixed_slot(mod_slot, fs) && pc->tdd_slot_bitmap[mod_slot].num_ul_symbols < 2)
        continue;
    }
    // we store PUCCH resources according to slot, TDD configuration and size of the vector containing PUCCH structures
    const int pucch_index = get_pucch_index(frame_slot.f, frame_slot.s, &cell->frame_structure, sched_ctrl->sched_pucch_size);
    NR_sched_pucch_t *curr_pucch = &sched_ctrl->sched_pucch[pucch_index];
    // if there is already a PUCCH in given frame and slot
    if (curr_pucch->active && curr_pucch->frame == frame_slot.f && curr_pucch->ul_slot == frame_slot.s) {
      LOG_D(NR_MAC,
            "pucch_acknack DL %4d.%2d, UL_ACK %4d.%2d Bits already in current PUCCH: SR %d DAI_C %d CSI %d\n",
            frame,
            slot,
            frame_slot.f,
            frame_slot.s,
            curr_pucch->sr_flag,
            curr_pucch->dai_c,
            curr_pucch->csi_bits);

      // in common PUCCH we can transmit at most 2 bits
      if (curr_pucch->dai_c == 2 && curr_pucch->csi_bits == 0 && !pucch_Config)
        continue;
      // if there is CSI but simultaneous HARQ+CSI is disable we can't schedule
      if (curr_pucch->csi_bits > 0 && !curr_pucch->simultaneous_harqcsi)
        continue;
      // TODO temporarily limit ack/nak to 3 bits because of performances of polar for PUCCH (required for > 11 bits)
      if (curr_pucch->csi_bits > 0 && curr_pucch->dai_c >= 3)
        continue;

      const int index = ul_buffer_index(frame_slot.f, frame_slot.s, n_slots_frame, cell->vrb_map_UL_size);
      NR_beam_alloc_t beam = beam_allocation_procedure(&cell->beam_info, frame_slot.f, frame_slot.s, ue_beam, n_slots_frame);
      AssertFatal(beam.idx >= 0, "Beam should have been allocated with previous PUCCH allocation, it should be available\n");
      uint16_t *vrb_map_UL = &cell->common_channels.vrb_map_UL[beam.idx][index * MAX_BWP_SIZE];

      // if there is SR or CSI and no HARQ, the multiplexing would be on the HARQ resource
      // so we would need to switch, but before we need to find an available resource
      NR_sched_pucch_t new_pucch = *curr_pucch;
      bool switch_resource = (curr_pucch->sr_flag || curr_pucch->csi_bits > 0) && curr_pucch->dai_c == 0;
      bool is_short_pucch = curr_pucch->csi_bits == 0;
      if (switch_resource) {
        if (!find_pucch_allocation(ul_bwp, vrb_map_UL, r_pucch, bwp_start, bwp_size, &new_pucch, is_short_pucch))
          continue;
      }

      // check if the number of bits to be scheduled can fit in current PUCCH
      // according to PUCCH code rate (if not we search for another allocation)
      // the number of bits in the check need to include possible SR (1 bit)
      // and the ack/nack bit to be scheduled (1 bit)
      // so the number of bits already scheduled in current pucch + SR flag + 1
      int tot_bits = curr_pucch->csi_bits + curr_pucch->dai_c + curr_pucch->sr_flag;
      if (curr_pucch->csi_bits + curr_pucch->dai_c > 2
          && !check_bits_vs_coderate_limit(pucch_Config, tot_bits + 1, new_pucch.resource_id))
        continue;

      // if we switched to a new PUCCH resource, we copy to current PUCCH and reserve it
      if (switch_resource) {
        *curr_pucch = new_pucch;
        if (is_short_pucch) {
          set_pucch0_vrb_occupation(curr_pucch, vrb_map_UL, bwp_start);
        } else {
          const NR_PUCCH_ResourceId_t res_id = curr_pucch->resource_id;
          NR_PUCCH_Resource_t *resource = get_pucch_resource(pucch_Config, &res_id);
          DevAssert(resource);
          set_pucch23_vrb_occupation(resource, vrb_map_UL, bwp_start);
        }
      }

      curr_pucch->timing_indicator = f;
      // if we already reached the limit for PUCCH F0 or 1, we need to switch to another format
      if (curr_pucch->dai_c == 2 && curr_pucch->csi_bits == 0) {
        const NR_PUCCH_ResourceSet_t *pucchresset = pucch_Config->resourceSetToAddModList->list.array[1];
        curr_pucch->resource_id = *pucchresset->resourceList.list.array[curr_pucch->resource_indicator];
        NR_PUCCH_Resource_t *resource = get_pucch_resource(pucch_Config,
                                                           pucchresset->resourceList.list.array[curr_pucch->resource_indicator]);
        // no need to check the other PRBs: symbol 13 is used only by PUCCH, and any other HARQ F2
        // resource overlapping this one would have required the PRB already reserved by PUCCH 0
        set_pucch23_vrb_occupation(resource, vrb_map_UL, bwp_start);
      }
      curr_pucch->dai_c++;
      LOG_D(NR_MAC,
            "DL %4d.%2d, UL_ACK %4d.%2d Scheduling ACK/NACK in PUCCH %d with timing indicator %d DAI %d CSI %d\n",
            frame,
            slot,
            curr_pucch->frame,
            curr_pucch->ul_slot,
            pucch_index,
            f,
            curr_pucch->dai_c,
            curr_pucch->csi_bits);
      return pucch_index; // index of current PUCCH structure
    } else if (curr_pucch->active) {
      LOG_E(NR_MAC,
            "current PUCCH inactive: curr_pucch frame.slot %d.%d not matching with computed frame.slot %d.%d\n",
            curr_pucch->frame,
            curr_pucch->ul_slot,
            frame_slot.f,
            frame_slot.s);
      memset(curr_pucch, 0, sizeof(*curr_pucch));
    } else { // unoccupied occasion
      NR_beam_alloc_t beam = beam_allocation_procedure(&cell->beam_info, frame_slot.f, frame_slot.s, ue_beam, n_slots_frame);
      if (beam.idx < 0) {
        LOG_D(NR_MAC,
              "DL %4d.%2d, UL_ACK %4d.%2d beam resources for this occasion are already occupied, move to the following occasion\n",
              frame,
              slot,
              frame_slot.f,
              frame_slot.s);
        continue;
      }
      curr_pucch->beam_idx = beam.idx;
      // checking if in ul_slot the resources potentially to be assigned to this PUCCH are available
      const int index = ul_buffer_index(frame_slot.f, frame_slot.s, n_slots_frame, cell->vrb_map_UL_size);
      uint16_t *vrb_map_UL = &cell->common_channels.vrb_map_UL[beam.idx][index * MAX_BWP_SIZE];
      bool valid = find_pucch_allocation(ul_bwp, vrb_map_UL, r_pucch, bwp_start, bwp_size, curr_pucch, true);
      if(!valid) {
        LOG_D(NR_MAC,
              "DL %4d.%2d, UL_ACK %4d.%2d PRB resources for this occasion are already occupied, move to the following occasion\n",
              frame,
              slot,
              frame_slot.f,
              frame_slot.s);
        reset_beam_status(&cell->beam_info, frame_slot.f, frame_slot.s, ue_beam, n_slots_frame, beam.new_beam);
        continue;
      }
      // allocating a new PUCCH structure for this occasion
      curr_pucch->active = true;
      curr_pucch->frame = frame_slot.f;
      curr_pucch->ul_slot = frame_slot.s;
      curr_pucch->timing_indicator = f; // index in the list of timing indicators
      curr_pucch->dai_c++;
      curr_pucch->r_pucch=r_pucch;

      LOG_D(NR_MAC,
            "DL %4d.%2d, UL_ACK %4d.%2d Scheduling ACK/NACK in PUCCH %d with timing indicator %d DAI %d\n",
            frame,
            slot,
            curr_pucch->frame,
            curr_pucch->ul_slot,
            pucch_index,
            f,
            curr_pucch->dai_c);
      // blocking resources for current PUCCH in VRB map
      set_pucch0_vrb_occupation(curr_pucch, vrb_map_UL, bwp_start);
      return pucch_index; // index of current PUCCH structure
    }
  }
  LOG_D(NR_MAC, "DL %4d.%2d, Couldn't find scheduling occasion for this HARQ process\n", frame, slot);
  return -1;
}

void nr_sr_reporting(gNB_MAC_INST *nrmac, nr_cell_sched_t *cell, frame_t SFN, slot_t slot)
{
  const NR_ServingCellConfigCommon_t *scc = cell->common_channels.ServingCellConfigCommon;
  FOR_EACH_CONNECTED_UE(&nrmac->UE_info, UE) {
    if (UE->pcell != cell)
      continue;
    NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
    NR_UE_UL_BWP_t *ul_bwp = &UE->current_UL_BWP;
    const int n_slots_frame = cell->frame_structure.numb_slots_frame;
    if (!nr_mac_ue_is_active(UE))
      continue;
    NR_PUCCH_Config_t *pucch_Config = ul_bwp->pucch_Config;

    if (!pucch_Config || !pucch_Config->schedulingRequestResourceToAddModList)
      continue;

    struct NR_PUCCH_Config__schedulingRequestResourceToAddModList *sr_list = pucch_Config->schedulingRequestResourceToAddModList;
    AssertFatal(sr_list->list.count > 0, "NO SR configuration available");
    for (int id = 0; id < sr_list->list.count; id++) {
      NR_SchedulingRequestResourceConfig_t *srConf = sr_list->list.array[id];
      int SR_period; int SR_offset;
      find_period_offset_SR(srConf, &SR_period, &SR_offset);
      // we schedule SR max_fb_time slots in advance
      const int NTN_gNB_Koffset = get_NTN_Koffset(scc);
      const fsn_t sched = get_fb_frame_slot(SFN, slot, ul_bwp->max_fb_time, n_slots_frame, NTN_gNB_Koffset);
      int sfn_sf = sched.f * n_slots_frame + sched.s;
      LOG_D(NR_MAC, "SR_resource_id %d: SR_period %d, SR_offset %d\n", id, SR_period, SR_offset);
      if ((sfn_sf - SR_offset) % SR_period != 0)
        continue;
      AssertFatal(is_ul_slot(sched.s, &cell->frame_structure), "SR slot %d is not set for an uplink slot\n", sched.s);
      LOG_D(NR_MAC, "%4d.%2d Scheduling Request UE %04x identified\n", sched.f, sched.s, UE->rnti);
      NR_PUCCH_ResourceId_t *PucchResourceId = srConf->resource;
      const int pucch_index = get_pucch_index(sched.f, sched.s, &cell->frame_structure, sched_ctrl->sched_pucch_size);
      NR_sched_pucch_t *curr_pucch = &sched_ctrl->sched_pucch[pucch_index];
      if (curr_pucch->active
          && curr_pucch->frame == sched.f
          && curr_pucch->ul_slot == sched.s)
        curr_pucch->sr_flag = true;
      else if (curr_pucch->active) {
        LOG_E(NR_MAC,
              "current PUCCH inactive: curr_pucch frame.slot %d.%d not matching with computed frame.slot %d.%d\n",
              curr_pucch->frame,
              curr_pucch->ul_slot,
              sched.f,
              sched.s);
        memset(curr_pucch, 0, sizeof(*curr_pucch));
        continue;
      } else {
        NR_beam_alloc_t beam = beam_allocation_procedure(&cell->beam_info,
                                                         sched.f,
                                                         sched.s,
                                                         UE->UE_beam_index,
                                                         n_slots_frame);
        AssertFatal(beam.idx >= 0, "Cannot allocate SR in any available beam\n");
        const int index = ul_buffer_index(sched.f, sched.s, n_slots_frame, cell->vrb_map_UL_size);
        uint16_t *vrb_map_UL = &cell->common_channels.vrb_map_UL[beam.idx][index * MAX_BWP_SIZE];
        const int bwp_start = ul_bwp->BWPStart;
        const int bwp_size = ul_bwp->BWPSize;
        NR_PUCCH_Resource_t *resource = get_pucch_resource(pucch_Config, PucchResourceId);
        bool ret = test_pucch0_vrb_occupation(resource, vrb_map_UL, bwp_start, bwp_size);
        if (!ret) {
          LOG_E(NR_MAC, "Cannot schedule SR. PRBs not available\n");
          continue;
        }
        set_pucch_allocation(resource, curr_pucch, -1, *PucchResourceId);
        curr_pucch->beam_idx = beam.idx;
        curr_pucch->frame = sched.f;
        curr_pucch->ul_slot = sched.s;
        curr_pucch->sr_flag = true;
        curr_pucch->r_pucch = -1;
        curr_pucch->active = true;
        set_pucch0_vrb_occupation(curr_pucch, vrb_map_UL, bwp_start);
      }
    }
  }
}
