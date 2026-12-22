/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

/*
 * \brief MAC data structures and constants
 */

#ifndef __LAYER2_NR_MAC_DEFS_H__
#define __LAYER2_NR_MAC_DEFS_H__

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "common/platform_constants.h"
#include "common/platform_types.h"
#include "common/utils/threadPool/notified_fifo.h"
#include "common/utils/ds/seq_arr.h"
#include "common/utils/ds/id_list.h"

/* IF */
#include "NR_UE_PHY_INTERFACE/NR_IF_Module.h"
#include "fapi_nr_ue_interface.h"

/* MAC */
#include "LAYER2/NR_MAC_COMMON/nr_mac.h"
#include "LAYER2/NR_MAC_COMMON/nr_mac_common.h"
#include "LAYER2/NR_MAC_COMMON/ue_capability_handler.h"
#include "mac_defs_sl.h"

/* RRC */
#include "NR_DRX-Config.h"
#include "NR_SchedulingRequestConfig.h"
#include "NR_BSR-Config.h"
#include "NR_TAG-Config.h"
#include "NR_PHR-Config.h"
#include "NR_RNTI-Value.h"
#include "NR_MIB.h"
#include "NR_MAC-CellGroupConfig.h"
#include "NR_PhysicalCellGroupConfig.h"
#include "NR_CellGroupConfig.h"
#include "NR_ServingCellConfig.h"
#include "NR_MeasConfig.h"
#include "NR_ServingCellConfigCommonSIB.h"
#include "NR_SL-BWP-ConfigCommon-r16.h"

/* position_t */
#include "executables/position_interface.h"

// ==========
// NR UE defs
// ==========

#define NR_BSR_TRIGGER_NONE      (0) /* No BSR Trigger */
#define NR_BSR_TRIGGER_REGULAR   (1) /* For Regular and ReTxBSR Expiry Triggers */
#define NR_BSR_TRIGGER_PERIODIC (2) /* For BSR Periodic Timer Expiry Trigger */

#define NR_INVALID_LCGID (NR_MAX_NUM_LCGID)

#define MAX_NUM_BWP_UE 5
#define NR_MAX_SR_ID 8  // SchedulingRequestId ::= INTEGER (0..7)

/*!\brief value for indicating BSR Timer is not running */
#define NR_MAC_UE_BSR_TIMER_NOT_RUNNING   (0xFFFF)

#define MAX_NB_SSB (64) // Maximum number of possible SSB indexes

// ===============
// DCI fields defs
// ===============

#define NBR_NR_FORMATS                   8     // The number of formats is 8 (0_0, 0_1, 1_0, 1_1, 2_0, 2_1, 2_2, 2_3)
#define NBR_NR_DCI_FIELDS               56    // The number of different dci fields defined in TS 38.212 subclause 7.3.1

#define IDENTIFIER_DCI_FORMATS           0
#define CARRIER_IND                      1
#define SUL_IND_0_1                      2
#define SLOT_FORMAT_IND                  3
#define PRE_EMPTION_IND                  4
#define BLOCK_NUMBER                     5
#define CLOSE_LOOP_IND                   6
#define BANDWIDTH_PART_IND               7
#define SHORT_MESSAGE_IND                8
#define SHORT_MESSAGES                   9
#define FREQ_DOM_RESOURCE_ASSIGNMENT_UL 10
#define FREQ_DOM_RESOURCE_ASSIGNMENT_DL 11
#define TIME_DOM_RESOURCE_ASSIGNMENT    12
#define VRB_TO_PRB_MAPPING              13
#define PRB_BUNDLING_SIZE_IND           14
#define RATE_MATCHING_IND               15
#define ZP_CSI_RS_TRIGGER               16
#define FREQ_HOPPING_FLAG               17
#define TB1_MCS                         18
#define TB1_NDI                         19
#define TB1_RV                          20
#define TB2_MCS                         21
#define TB2_NDI                         22
#define TB2_RV                          23
#define MCS                             24
#define NDI                             25
#define RV                              26
#define HARQ_PROCESS_NUMBER             27
#define DAI_                            28
#define FIRST_DAI                       29
#define SECOND_DAI                      30
#define TB_SCALING                      31
#define TPC_PUSCH                       32
#define TPC_PUCCH                       33
#define PUCCH_RESOURCE_IND              34
#define PDSCH_TO_HARQ_FEEDBACK_TIME_IND 35
#define SRS_RESOURCE_IND                36
#define PRECOD_NBR_LAYERS               37
#define ANTENNA_PORTS                   38
#define TCI                             39
#define SRS_REQUEST                     40
#define TPC_CMD                         41
#define CSI_REQUEST                     42
#define CBGTI                           43
#define CBGFI                           44
#define PTRS_DMRS                       45
#define BETA_OFFSET_IND                 46
#define DMRS_SEQ_INI                    47
#define UL_SCH_IND                      48
#define PADDING_NR_DCI                  49
#define SUL_IND_0_0                     50
#define RA_PREAMBLE_INDEX               51
#define SUL_IND_1_0                     52
#define SS_PBCH_INDEX                   53
#define PRACH_MASK_INDEX                54
#define RESERVED_NR_DCI                 55

// Define the UE L2 states with X-Macro
#define NR_UE_L2_STATES \
  UE_STATE(UE_NOT_SYNC) \
  UE_STATE(UE_NOT_SYNC_RECONF) \
  UE_STATE(UE_BARRED) \
  UE_STATE(UE_RECEIVING_SIB) \
  UE_STATE(UE_IDLE) \
  UE_STATE(UE_PERFORMING_RA) \
  UE_STATE(UE_CONNECTED) \
  UE_STATE(UE_DETACHING)

// ===============================================
// SSB to RO mapping public defines and structures
// ===============================================
#define MAX_SSB_PER_RO (16) // Maximum number of SSBs that can be mapped to a single RO
#define MAX_TDM (7) // Maximum nb of PRACH occasions TDMed in a slot
#define MAX_FDM (8) // Maximum nb of PRACH occasions FDMed in a slot

// PRACH occasion details
typedef struct prach_occasion_info {
  int start_symbol; // 0 - 13 (14 symbols in a slot)
  int fdm; // 0-7 (possible values of msg1-FDM: 1, 2, 4 or 8)
  int slot;
  int format; // RO preamble format
  int frame_info[2];
  int association_period_idx;
} prach_occasion_info_t;

typedef enum {
  phr_cause_prohibit_timer = 0,
  phr_cause_periodic_timer,
  phr_cause_phr_config,
} NR_UE_PHR_Reporting_cause_t;

/*!\brief UE layer 2 status */
typedef enum {
#define UE_STATE(state) state,
  NR_UE_L2_STATES
#undef UE_STATE
} NR_UE_L2_STATE_t;

#define MAX_NB_CYCLIC_SHIFT (4)
typedef enum {
  pucch_format0_nr  = 1,
  pucch_format1_nr  = 2,
  pucch_format2_nr  = 3,
  pucch_format3_nr  = 4,
  pucch_format4_nr  = 5
} pucch_format_nr_t;
typedef struct {
  pucch_format_nr_t format;
  uint8_t startingSymbolIndex;
  uint8_t nrofSymbols;
  uint16_t PRB_offset;
  uint8_t nb_CS_indexes;
  uint8_t initial_CS_indexes[MAX_NB_CYCLIC_SHIFT];
} initial_pucch_resource_t;

typedef enum {
  GO_TO_IDLE,
  GO_TO_IDLE_KEEP_CAMPED,
  DETACH,
  RE_ESTABLISHMENT,
  RRC_SETUP_REESTAB_RESUME,
  UL_SYNC_LOST_T430_EXPIRED,
  T304_EXPIRED,
  REJECT,
} NR_UE_MAC_reset_cause_t;

typedef struct {
  // after multiplexing buffer remain for each lcid
  int32_t LCID_buffer_remain;
  // logical channel group id of this LCID
  long LCGID;
  // Bj bucket usage per lcid
  int32_t Bj;
  NR_timer_t Bj_timer;
} NR_LC_SCHEDULING_INFO;

typedef struct {
  bool active_SR_ID;
  /// SR pending as defined in 38.321
  bool pending;
  /// SR_COUNTER as defined in 38.321
  uint32_t counter;
  /// sr ProhibitTimer
  NR_timer_t prohibitTimer;
  // Maximum number of SR transmissions
  uint32_t maxTransmissions;
} nr_sr_info_t;

typedef struct {
  bool is_configured;
  ///timer before triggering a periodic PHR
  NR_timer_t periodicPHR_Timer;
  ///timer before triggering a prohibit PHR
  NR_timer_t prohibitPHR_Timer;
  ///DL Pathloss change value
  uint16_t PathlossLastValue;
  ///number of subframe before triggering a periodic PHR
  int16_t periodicPHR_SF;
  ///number of subframe before triggering a prohibit PHR
  int16_t prohibitPHR_SF;
  ///DL Pathloss Change in db
  uint16_t PathlossChange_db;
  int phr_reporting;
  bool was_mac_reset;
} nr_phr_info_t;

// LTE structure, might need to be adapted for NR
typedef struct {
  // lcs scheduling info
  NR_LC_SCHEDULING_INFO lc_sched_info[NR_MAX_NUM_LCID];
  // SR INFO
  nr_sr_info_t sr_info[NR_MAX_SR_ID];
  /// BSR report flag management
  uint8_t BSR_reporting_active;
  // LCID triggering BSR
  NR_LogicalChannelIdentity_t regularBSR_trigger_lcid;
  // logicalChannelSR-DelayTimer
  NR_timer_t sr_DelayTimer;
  /// retxBSR-Timer
  NR_timer_t retxBSR_Timer;
  /// periodicBSR-Timer
  NR_timer_t periodicBSR_Timer;

  nr_phr_info_t phr_info;
} NR_UE_SCHEDULING_INFO;

typedef enum {
  nrRA_UE_IDLE,
  nrRA_GENERATE_PREAMBLE,
  nrRA_WAIT_RAR,
  nrRA_WAIT_MSGB,
  nrRA_WAIT_CONTENTION_RESOLUTION,
  nrRA_SUCCEEDED,
  nrRA_FAILED,
} nrRA_UE_state_t;

static const char *const nrra_ue_text[] =
    {"UE_IDLE", "GENERATE_PREAMBLE", "WAIT_RAR", "WAIT_MSGB", "WAIT_CONTENTION_RESOLUTION", "RA_SUCCEEDED", "RA_FAILED"};

typedef struct {
  /// Preamble Tx Counter
  uint8_t preamble_tx_counter;
  /// Preamble Power Ramping Counter
  uint8_t preamble_power_ramping_cnt;
  /// 2-step RA power offset
  int power_offset_2step;
  /// Target received power at gNB. Baseline is range -202..-60 dBm. Depends on delta preamble, power ramping counter and step.
  int ra_preamble_rx_target_power;
  /// RA Preamble Power Ramping Step in dB
  uint32_t preamble_power_ramping_step;
  /// UE configured maximum output power
  int Pc_max;
} NR_PRACH_RESOURCES_t;

typedef struct {
  bool active;
  uint32_t preamble_index;
  uint32_t ssb_index;
  uint32_t prach_mask;
} NR_pdcch_order_config_t;

typedef struct {
  /* when present, dedicated PUCCH-Resource (9.2.3/9.2.5), else Table 9.2.1-1 common HARQ-ACK */
  NR_PUCCH_Resource_t *pucch_resource;
  uint32_t ack_payload;
  int harq_ack_pucch_res_ind;
  uint8_t sr_payload;
  nfapi_nr_ue_csi_payload_t csi_payload;
  int n_sr;
  int n_harq;
  int n_CCE;
  int N_CCE;
  /* r_PUCCH from TS 38.213 9.2.1 (resource index 0..15), -1 if unused */
  int initial_pucch_id;
  /* ASN.1 pucch-ResourceCommon set (row index of Table 9.2.1-1) */
  int pucch_ResourceCommon;
} PUCCH_sched_t;

typedef struct {
  int sched_frame;
  int sched_slot;
  fapi_nr_ul_config_pucch_pdu pucch_pdu;
} RA_PUCCH_SCHED_t;

typedef struct {
  // pointer to RACH config dedicated
  NR_RACH_ConfigDedicated_t *rach_ConfigDedicated;
  /// state of RA procedure
  nrRA_UE_state_t ra_state;
  /// RA contention type
  bool cfra;
  /// RA type
  nr_ra_type_t ra_type;
  /// MsgB SuccessRAR MAC subheader
  int8_t MsgB_R;
  int8_t MsgB_CH_ACESS_CPEXT;
  uint8_t MsgB_TPC;
  int8_t MsgB_HARQ_FTI;
  uint16_t timing_advance_command;
  int8_t PUCCH_RI;
  /// RA-rnti
  uint16_t ra_rnti;
  /// MsgB RNTI
  uint16_t MsgB_rnti;
  /// Temporary CRNTI
  uint16_t t_crnti;
  /// a downlink assignment was received for this Temporary C-RNTI (TS 38.321 5.3.1)
  bool t_crnti_dl_assigned;
  /// Random-access procedure flag
  bool RA_active;
  /// Random-access preamble index
  int ra_PreambleIndex;
  int zeroCorrelationZoneConfig;
  int restricted_set_config;
  // selected SSB for RACH (not the SSB-Index but the cumulative index, excluding not trasmitted SSBs)
  int ra_ssb;
  /// Random-access response window timer
  NR_timer_t response_window_timer;
  int response_window_setup_time;
  /// Random-access backoff timer
  NR_timer_t RA_backoff_timer;
  int RA_backoff_limit;
  uint8_t scaling_factor_bi;
  /// Flag to indicate whether preambles Group A is selected
  bool RA_GroupA;
  /// RA max number of preamble transmissions
  int preambleTransMax;
  /// Received TPC command (in dB) from RAR
  int8_t Msg3_TPC;
  /// RA Msg3 size in bytes
  uint8_t Msg3_size;
  /// Msg3 buffer
  uint8_t *Msg3_buffer;
  // initial Random Access Preamble power
  int preambleRxTargetPower;
  int msg3_deltaPreamble;
  int preambleReceivedTargetPower_config;
  RA_PUCCH_SCHED_t *ra_pucch;

  /// Random-access Contention Resolution Timer
  NR_timer_t contention_resolution_timer;
  /// Transmitted UE Contention Resolution Identifier
  uint8_t cont_res_id[6];

  NR_pdcch_order_config_t pdcch_order;

  NR_PRACH_RESOURCES_t prach_resources;

  bool new_ssb;
  int num_fd_occasions;
  int ra_config_index;
  ssb_ro_preambles_t ssb_ro_config;
  int association_periods;
  prach_occasion_info_t sched_ro_info;
  int ro_mask_index;
} RA_config_t;

typedef struct {
  bool active;
  bool ack_received;
  uint8_t feedback_cw_idx; // transmitted codeword, independent of the HARQ transport block
  uint8_t  pucch_resource_indicator;
  /* -1: dedicated PUCCH-Config (38.213 9.2.3)
   * else: ASN.1 pucch-ResourceCommon Table 9.2.1-1 row 0..15, frozen at DCI */
  int pucch_ResourceCommon;
  frame_t ul_frame;
  int ul_slot;
  uint8_t ack;
  int n_CCE;
  int N_CCE;
  int dai_cumul;
  int8_t delta_pucch;
  uint32_t R;
  uint32_t TBS;
  int last_ndi;
  int round;
  /// TB of this HARQ process already delivered to upper layers (TS 38.321 5.3.2.2)
  bool tb_delivered;
} NR_UE_DL_HARQ_STATUS_t;

typedef struct {
  uint32_t R;
  uint32_t TBS;
  int last_ndi;
  int round;
} NR_UE_UL_HARQ_INFO_t;

typedef struct {
  uint8_t source_id;
  uint16_t dest_id;
  uint8_t cast_type;
  int last_ndi;
  /* SCI-2 and the SL-SCH fixed header carry complementary portions of each
   * 24-bit Layer-2 identity. The header portions are only known once the TB is
   * decoded, so they complete the receiving-process key at delivery time. */
  uint16_t mac_source_id;
  uint8_t mac_dest_id;
  bool delivered;
} NR_UE_SL_RX_HARQ_INFO_t;

typedef struct {
  uint8_t freq_hopping;
  uint8_t mcs;
  uint8_t Msg3_t_alloc;
  uint16_t Msg3_f_alloc;
} RAR_grant_t;

typedef struct {
  /// SSB RSRP in dBm
  int ssb_rsrp_dBm;
  float ssb_sinr_dB;
} NR_SSB_meas_t;

typedef struct {
  int rsrp_dBm;
  uint8_t ri;
  uint8_t i_1_1;
  uint8_t i_1_2;
  uint8_t i_1_3;
  uint8_t i_2;
  uint8_t cqi;
} NR_CSIRS_meas_t;

typedef enum ta_type {
  no_ta = 0,
  adjustment_ta,
  rar_ta,
} ta_type_t;

typedef struct NR_UL_TIME_ALIGNMENT {
  /// TA command received from the gNB
  ta_type_t ta_apply;
  int ta_command;
  int frame;
  int slot;
} NR_UL_TIME_ALIGNMENT_t;

// List of all the possible SSBs and their details
typedef struct ssb_list_info {
  int nb_tx_ssb;
  int nb_ssb_per_index[MAX_NB_SSB];
} ssb_list_info_t;

typedef struct NR_sched_pssch {
  int frame;
  int slot;
  int mu;

  /// RB allocation within active uBWP
  uint16_t rbSize;
  uint16_t rbStart;

  /// MCS
  uint8_t mcs;

  /// TBS-related info
  uint16_t R;
  uint8_t Qm;
  uint32_t tb_size;

  /// UL HARQ PID to use for this UE, or -1 for "any new"
  int8_t sl_harq_pid;
  uint16_t source_id;
  uint16_t dest_id;
  uint8_t cast_type;
  bool harq_feedback;
  uint8_t second_stage_sci_format;
  uint16_t pssch_start_subchannel;
  uint16_t pssch_num_subchannels;
  uint8_t nrOfLayers;
  //NR_pusch_dmrs_t dmrs_info;
} NR_sched_pssch_t;

typedef struct {
  bool is_waiting;
  bool is_active;
  uint8_t ndi;
  uint8_t round;
  uint16_t feedback_slot;
  uint16_t feedback_frame;
  int8_t sl_harq_pid;

  /// sched_pusch keeps information on MCS etc used for the initial transmission
  NR_sched_pssch_t sched_pssch;
} NR_UE_sl_harq_t;

typedef struct SL_sched_feedback {
  int16_t feedback_slot;
  int16_t feedback_frame;
  int16_t harq_feedback;
  uint8_t dai_c;
  bool    active;
  uint8_t freq_hop_flag;
  uint8_t group_hop_flag;
  uint8_t sequence_hop_flag;
  uint16_t second_hop_prb;
  uint8_t nr_of_symbols;
  uint8_t start_symbol_index;
  uint8_t hopping_id;
  uint16_t prb;
  uint16_t sl_bwp_start;
  uint16_t initial_cyclic_shift;
  uint8_t mcs;
  uint8_t bit_len_harq;
  uint16_t source_id;
  uint16_t dest_id;
  uint8_t cast_type;
  uint8_t second_stage_sci_format;
  uint16_t pssch_start_subchannel;
  uint16_t pssch_num_subchannels;
} SL_sched_feedback_t;

typedef struct {

  // sidelink bytes that are currently scheduled
  int sched_sl_bytes;
  /// Sched PSSCH: scheduling decisions, copied into HARQ and cleared every TTI
  NR_sched_pssch_t sched_pssch;

  // Used on PSFCH transmitter
  SL_sched_feedback_t *sched_psfch;
  int sched_psfch_size;

  /// total amount of data awaiting for this UE
  uint32_t num_total_bytes;
  uint16_t sl_pdus_total;
  /// per-LC status data
  mac_rlc_status_resp_t rlc_status[NR_MAX_NUM_LCID];

  /// information about every sidelink transmit HARQ process
  NR_UE_sl_harq_t sl_harq_processes[NR_MAX_HARQ_PROCESSES];
  /// receiving sidelink HARQ state, indexed by the SCI sidelink process ID
  /// UL HARQ processes that are free
  id_list_t available_sl_harq;
  /// UL HARQ processes that await feedback
  id_list_t feedback_sl_harq;
  /// UL HARQ processes that await retransmission
  id_list_t retrans_sl_harq;
  /// UE-selected maximum MCS
  uint8_t sl_max_mcs;

} NR_SL_UE_sched_ctrl_t;

#define MAX_SL_UE_CONNECTIONS 8
#define CUR_SL_UE_CONNECTIONS 1

typedef struct NR_UE_sl_mac_stats {
  NR_mac_dir_stats_t sl;
  uint32_t slsch_DTX;
  uint64_t slsch_total_bytes_scheduled;
  int cumul_rsrp;
  uint8_t num_rsrp_meas;
  uint32_t cumul_round[5];
} NR_UE_sl_mac_stats_t;

typedef struct {
  uid_t uid; // unique ID of this UE
  /// scheduling control info
  NR_SL_UE_sched_ctrl_t UE_sched_ctrl;
  NR_UE_sl_mac_stats_t mac_sl_stats;
} NR_SL_UE_info_t;

#define SL_UE_iterator(BaSe, VaR) NR_SL_UE_info_t ** VaR##pptr=BaSe, *VaR; while ((VaR=*(VaR##pptr++)))

typedef struct {

  NR_SL_UE_info_t *list[MAX_SL_UE_CONNECTIONS+1];
  uid_allocator_t ue_allocator;
} NR_SL_UEs_t;

typedef struct {
  int16_t frame;
  int16_t slot;
} frameslot_t;

typedef struct {
  frameslot_t frame_slot;
  uint16_t rsvp; // The resource reservation period in ms
  uint8_t subch_len; // The total number of the sub-channel allocated
  uint8_t subch_start; // The index of the starting sub-channel allocated
  uint8_t prio; // The priority
  int16_t sl_rsrp; // The measured RSRP value over the used resource blocks
  uint8_t gap_re_tx1; // Gap for a first retransmission in absolute slots
  uint8_t subch_startre_tx1; // The index of the starting sub-channel allocated
                          // to first retransmission
  uint8_t gap_re_tx2; // Gap for a second retransmission in absolute slots
  uint8_t subch_startre_tx2; // The index of the starting sub-channel allocated
                          // to second retransmission
} sensing_data_t;


typedef enum {
  c1, c2, c3, c4, c5, c6, c7
} allowed_rsc_selection_t;

typedef struct {
  uint16_t num_sl_pscch_rbs;
  uint16_t sl_pscch_sym_start;
  uint16_t sl_pscch_sym_len;
  uint16_t sl_pssch_sym_start;
  uint16_t sl_pssch_sym_len;
  uint16_t sl_subchan_size;
  uint16_t sl_max_num_per_reserve;
  uint8_t sl_psfch_period;
  uint8_t sl_min_time_gap_psfch;
  uint8_t sl_min_time_gap_processing;
  frameslot_t sfn;
  uint8_t sl_subchan_start;
  uint8_t sl_subchan_len;
  bool slot_busy;
} sl_resource_info_t;

/**
 * \brief Structure to denote a future resource reserved by another UE
 *
 * This data structure represents resources excluded by step 6c) of the
 * TS 38.214 Sec. 8.1.4 sensing algorithm.
 */
typedef struct {
  frameslot_t sfn; // The SfnSf
  uint16_t rsvp; // The resource reservation period in ms
  uint8_t sb_ch_length; // The total number of the sub-channel allocated
  uint8_t sb_ch_start; // The index of the starting sub-channel allocated
  uint8_t prio; // The priority
  double sl_rsrp; // The measured RSRP value over the used resource blocks
} reserved_resource_t;

typedef struct {
  // PSCCH
  uint16_t num_sl_pscch_rbs; // Indicates the number of PRBs for PSCCH in a resource pool where it is not
                             // greater than the number PRBs of the subchannel.
  uint16_t sl_pscch_sym_start; // Indicates the starting symbol used for sidelink PSCCH in a slot
  uint16_t sl_pscch_sym_len; // Indicates the total number of symbols available for sidelink PSCCH
  // PSSCH
  uint16_t sl_pssch_sym_start; // Indicates the starting symbol used for sidelink PSSCH in a slot
  uint16_t sl_pssch_sym_len; // Indicates the total number of symbols available for sidelink PSSCH
  bool sl_has_psfch; // Indicates whether PSFCH is present in the slot
                     // subchannel size in RBs
  uint16_t sl_sub_chan_size; // Indicates the subchannel size in number of RBs
  uint16_t sl_max_num_per_reserve; // The maximum number of reserved PSCCH/PSSCH resources
                                   // that can be indicated by an SCI.
  uint64_t abs_slot_index; // Indicates the the absolute slot index
  uint32_t slot_offset; // Indicates the positive offset between two slots
} slot_info_t;


typedef struct nr_lcordered_info_s {
  // logical channels ids ordered as per priority
  NR_LogicalChannelIdentity_t lcid;
  int sr_id;
  long priority;
  uint32_t pbr; // in B/s (UINT_MAX = infinite)
  // Bucket size per lcid
  uint32_t bucket_size;
  bool sr_DelayTimerApplied;
  bool lc_SRMask;
  nr_lcid_rb_t rb;
  bool rb_suspended;
} nr_lcordered_info_t;

typedef struct {
  uint8_t payload[NR_CCCH_PAYLOAD_SIZE_MAX];
} __attribute__ ((__packed__)) NR_CCCH_PDU;

typedef struct {
  long otherSI_SS_id;
  long ra_SS_id;
  long paging_SS_id;
  NR_ControlResourceSet_t *commonControlResourceSet;
  A_SEQUENCE_OF(NR_ControlResourceSet_t) list_Coreset;
  A_SEQUENCE_OF(NR_SearchSpace_t) list_common_SS;
  A_SEQUENCE_OF(NR_SearchSpace_t) list_SS;
} NR_BWP_PDCCH_t;

typedef enum {
  WIDEBAND_ON_PUCCH,
  SUBBAND_ON_PUCCH,
  ON_PUSCH
} CSI_mapping_t;

typedef struct {
  uint64_t rounds[NR_MAX_HARQ_ROUNDS_FOR_STATS];
  uint64_t total_bits;
  uint64_t total_symbols;
  uint64_t target_code_rate;
  uint64_t qam_mod_order;
  uint64_t rb_size;
  uint64_t nr_of_symbols;
} ue_mac_dir_stats_t;

typedef struct {
  ue_mac_dir_stats_t dl;
  ue_mac_dir_stats_t ul;
  uint32_t bad_dci;
  uint32_t ulsch_DTX;
  uint64_t ulsch_total_bytes_scheduled;
  uint32_t pucch0_DTX;
  int cumul_rsrp;
  uint8_t num_rsrp_meas;
  char srs_stats[50]; // Statistics may differ depending on SRS usage
  int pusch_snrx10;
  int deltaMCS;
  int NPRB;
} ue_mac_stats_t;

typedef enum {
  NR_SI_INFO,
  NR_SI_INFO_v1700
} nr_si_info_type;

typedef struct {
  nr_si_info_type type;
  long si_Periodicity;
  long si_WindowPosition;
} si_schedinfo_config_t;

typedef struct {
  int si_window_start;
  int si_WindowLength;
  A_SEQUENCE_OF(si_schedinfo_config_t) si_SchedInfo_list;
} si_schedInfo_t;

typedef struct {
  // Paging Cycle in Radio Frames
  uint16_t T;
  // Number of Paging Frames per Paging Cycle
  uint16_t N;
  // Number of Paging Occasions per Paging Frame
  uint8_t Ns;
  // Offset of the first Paging Frame in the Paging Cycle
  uint8_t PF_offset;
  // Number of PDCCH Monitoring Occasions per SSB in the Paging Occasion
  uint8_t X;
  // Number of entries in firstPDCCH-MonitoringOccasionOfPO
  uint8_t first_mo_of_po_count;
  // First PDCCH MO index of (i_s+1)-th PO within the PF (TS 38.331 PCCH-Config,
  // firstPDCCH-MonitoringOccasionOfPO list)
  uint16_t first_mo_of_po[NR_PCCH_MAX_PO];
  // UE_ID for paging PF/PO (TS 38.304 §7.1)
  uint16_t ue_id;
} nr_ue_paging_cfg_t;

/*!\brief Top level UE MAC structure */
#define NR_UE_MAX_PRS_GNBS 12
#define NR_UE_MAX_PRS_RESOURCES 64

typedef struct {
  uint16_t sequence_id;
  uint8_t comb_offset;
  uint8_t num_symbols;
  uint8_t first_symbol;
  uint16_t slot_offset;
} nr_ue_prs_resource_t;

/// DL PRS resource set
typedef struct {
  uint32_t period;
  uint32_t offset;
  uint8_t repetition;
  uint8_t time_gap;
  uint8_t comb_size;
  uint16_t num_rb;
  uint16_t start_rb;
  uint8_t cp_type;
  uint8_t num_resources;
  nr_ue_prs_resource_t resource[];
} nr_ue_prs_config_t;

typedef struct NR_UE_MAC_INST_s {
  module_id_t ue_id;
  NR_UE_L2_STATE_t state;
  int servCellIndex;
  long physCellId;
  bool get_sib1;
  bool get_otherSI[MAX_SI_GROUPS];
  NR_MIB_t *mib;

  si_schedInfo_t si_SchedInfo;
  nr_ue_paging_cfg_t paging_cfg;
  ssb_list_info_t ssb_list;

  NR_UE_ServingCell_Info_t sc_info;
  A_SEQUENCE_OF(NR_UE_DL_BWP_t) dl_BWPs;
  A_SEQUENCE_OF(NR_UE_UL_BWP_t) ul_BWPs;
  NR_BWP_PDCCH_t config_BWP_PDCCH[MAX_NUM_BWP_UE];
  NR_ControlResourceSet_t *coreset0;
  NR_SearchSpace_t *search_space_zero;
  NR_UE_DL_BWP_t *current_DL_BWP;
  nr_ue_prs_config_t **prs_config;
  int prs_num_gnbs;
  NR_UE_UL_BWP_t *current_UL_BWP;

  bool harq_ACK_SpatialBundlingPUCCH;
  bool harq_ACK_SpatialBundlingPUSCH;

  uint32_t uecap_maxMIMO_PDSCH_layers;
  uint32_t uecap_maxMIMO_PUSCH_layers_cb;
  uint32_t uecap_maxMIMO_PUSCH_layers_nocb;
  NR_feature_set_ids_t uecap_fs_ids;

  NR_UL_TIME_ALIGNMENT_t ul_time_alignment;
  NR_TDD_UL_DL_ConfigCommon_t *tdd_UL_DL_ConfigurationCommon;
  frame_structure_t frame_structure;

// sidelink
  NR_SL_BWP_ConfigCommon_r16_t *sl_bwp;
  int max_fb_time;
  NR_SL_ResourcePool_r16_t *sl_rx_res_pool;
  NR_SL_ResourcePool_r16_t *sl_tx_res_pool;

  /* Random Access */
  /// CRNTI
  uint16_t crnti;
  /// RA configuration
  RA_config_t ra;
  /// SSB index from MIB decoding
  uint8_t mib_ssb;
  uint32_t mib_additional_bits;
  int mib_frame;

  nr_csi_report_t csi_report_template[MAX_CSI_REPORTCONFIG];

  ////	FAPI-like interface message
  fapi_nr_ul_config_request_t *ul_config_request;
  fapi_nr_dl_config_request_t *dl_config_request;

  ///     Interface module instances
  nr_ue_if_module_t       *if_module;
  nr_phy_config_t         phy_config;
  nr_synch_request_t      synch_request;

  // order lc info
  A_SEQUENCE_OF(nr_lcordered_info_t) lc_ordered_list;
  NR_UE_SCHEDULING_INFO scheduling_info;
  NR_timer_t *data_inactivity_timer;

  int dmrs_TypeA_Position;
  int p_Max;
  int p_Max_alt;

  long pdsch_HARQ_ACK_Codebook;

  NR_Type0_PDCCH_CSS_config_t type0_PDCCH_CSS_config;
  frequency_range_t frequency_range;
  uint16_t nr_band;
  uint8_t ssb_subcarrier_offset;
  int ssb_start_subcarrier;
  uint64_t dl_frequency;
  int numerology;
  int rx2tx_capability;

  NR_SSB_meas_t ssb_measurements[MAX_NB_SSB];
  NR_CSIRS_meas_t csirs_measurements;
  ssb_ro_preambles_t ssb_ro_preambles;

  dci_pdu_rel15_t def_dci_pdu_rel15[NR_MAX_SLOTS_PER_FRAME][8];

  // Defined for abstracted mode
  NR_UE_DL_HARQ_STATUS_t dl_harq_info[NR_MAX_HARQ_PROCESSES][2]; // history and feedback for each transport block
  NR_UE_UL_HARQ_INFO_t ul_harq_info[NR_MAX_HARQ_PROCESSES];
  NR_UE_SL_RX_HARQ_INFO_t sl_rx_harq_info[NR_MAX_HARQ_PROCESSES];

  NR_TAG_Id_t tag_Id;
  A_SEQUENCE_OF(NR_TAG_t) TAG_list;
  NR_TimeAlignmentTimer_t timeAlignmentTimerCommon;
  NR_timer_t time_alignment_timer;

  //SIDELINK MAC PARAMETERS
  sl_nr_ue_mac_params_t *SL_MAC_PARAMS;

    // SIDELINK Scheduling fields
  NR_SL_UEs_t sl_info;

  nr_sci_pdu_t sci1_pdu;
  nr_sci_pdu_t sci2_pdu;
  /* Sized like the UL-SCH scheduler's own PDU buffer, so any transport block
   * the LDPC segmentation can carry fits whatever the pool configures. */
  uint8_t slsch_payload[MAX_NUM_NR_XLSCH_SEGMENTS_PER_LAYER * NR_MAX_NB_LAYERS * 1056];
  time_stats_t rlc_data_req;
  int src_id;
  bool is_synced;

  allowed_rsc_selection_t rsc_selection_method; // Flag to enable NR Sidelink resource selection based on
                                                // sensing; otherwise, use random selection
  double m_slProbResourceKeep; // Sidelink probability of keeping a resource after resource
                                   // re-selection counter reaches zero
  seq_arr_t sl_sensing_data; // List to store sensing data
  uint8_t sl_resel_counter;  // The resource selection counter
  uint16_t sl_c_resel;       // The C_resel counter
  seq_arr_t sl_transmit_history; // History of slots used for transmission

  /// bitmap of ULSCH slots, can hold up to 160 slots
  uint64_t ulsch_slot_bitmap[3];
  seq_arr_t *sl_candidate_resources;
  uint16_t reselection_timer;
  int sl_prev_rx_frame; ///< last RX frame scheduled (deduplication guard); initialized to -1
  int sl_prev_rx_slot;  ///< last RX slot scheduled (deduplication guard); initialized to -1

  // PUCCH closed loop power control state
  int G_b_f_c;
  bool pucch_power_control_initialized;
  int f_b_f_c;
  bool pusch_power_control_initialized;
  int delta_msg2;
  bool msg3_C_RNTI;
  bool sr_fallback_ra_triggered; // SR-fallback RA triggered; block re-trigger until PUCCH SR resource is restored
  pthread_mutex_t if_mutex;
  ue_mac_stats_t stats;
  notifiedFIFO_t input_nf;
  // set when mac configuration changes during reconf with sync
  // reset when pdcch config is changed after pbch read after reconf
  bool update_pdcch_config;

  /// source PCell values its SIB1 doesn't provide, to revert back to the source PCell upon T304 expiry
  struct {
    long physCellId;
    uint32_t dl_frequency;
    uint32_t uplink_frequency;
  } ho_source;
} NR_UE_MAC_INST_t;

static inline int GET_NTN_UE_K_OFFSET(const fapi_nr_ntn_config_t *ntn_ta, int scs)
{
  return (int)ntn_ta->cell_specific_k_offset << scs;
}

static inline long GET_DURATION_RX_TO_TX(const NR_UE_MAC_INST_t *mac, int scs)
{
  return mac->rx2tx_capability + (mac->phy_config.config_req.ntn_config.cell_specific_k_offset << scs);
}

// Remedy appended to the RX-to-TX assertions; arguments: UE RX-to-TX time (slots), configured --ue-capability-rx2tx
#define RX_TO_TX_HINT                                                                                                  \
  "With an OAI gNB set min_rxtxtime to at least %ld; with another gNB lower --ue-capability-rx2tx (now %d) if the UE " \
  "processing keeps up with the shorter time.\n"

/*@}*/
#endif /*__LAYER2_MAC_DEFS_H__ */
