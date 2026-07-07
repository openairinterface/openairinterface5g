/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

/*!
 * \brief definition of configuration parameters for all gNodeB modules
 */

#ifndef __GNB_APP_MACRLC_NR_PARAMDEF__H__
#define __GNB_APP_MACRLC_NR_PARAMDEF__H__

/*----------------------------------------------------------------------------------------------------------------------------------------------------*/

/* MACRLC configuration section names   */
#define MACRLC_LIST                          "MACRLCs"

/* MACRLC configuration parameters names   */
#define MACRLC_TRANSPORT_N_PREFERENCE        "tr_n_preference"
#define MACRLC_LOCAL_N_ADDRESS               "local_n_address"
#define MACRLC_LOCAL_N_ADDRESS_F1U           "local_n_address_f1u"
#define MACRLC_REMOTE_N_ADDRESS              "remote_n_address"
#define MACRLC_LOCAL_N_PORTD                 "local_n_portd"
#define MACRLC_REMOTE_N_PORTD                "remote_n_portd"
#define MACRLC_TRANSPORT_S_PREFERENCE        "tr_s_preference"
#define MACRLC_TRANSPORT_S_SHM_PREFIX "tr_s_shm_prefix"
#define MACRLC_TRANSPORT_S_POLL_CORE "tr_s_poll_core"
#define MACRLC_LOCAL_S_ADDRESS               "local_s_address"
#define MACRLC_REMOTE_S_ADDRESS              "remote_s_address"
#define MACRLC_LOCAL_S_PORTC                 "local_s_portc"
#define MACRLC_LOCAL_S_PORTD                 "local_s_portd"
#define MACRLC_ULSCH_MAX_FRAME_INACTIVITY    "ulsch_max_frame_inactivity"
#define MACRLC_PUSCHTARGETSNRX10             "pusch_TargetSNRx10"
#define MACRLC_PUCCHTARGETSNRX10             "pucch_TargetSNRx10"
#define MACRLC_UL_PRBBLACK_SNR_THRESHOLD     "ul_prbblack_SNR_threshold"
#define MACRLC_PUCCHFAILURETHRES             "pucch_FailureThres"
#define MACRLC_PUSCHFAILURETHRES             "pusch_FailureThres"
#define MACRLC_DL_BLER_TARGET                "dl_bler_target"
#define MACRLC_DL_BLER_STEP                  "dl_bler_step"
#define MACRLC_DL_MIN_MCS                    "dl_min_mcs"
#define MACRLC_DL_MAX_MCS                    "dl_max_mcs"
#define MACRLC_UL_BLER_TARGET                "ul_bler_target"
#define MACRLC_UL_BLER_STEP                  "ul_bler_step"
#define MACRLC_UL_MIN_MCS                    "ul_min_mcs"
#define MACRLC_UL_MAX_MCS                    "ul_max_mcs"
#define MACRLC_DL_HARQ_ROUND_MAX             "dl_harq_round_max"
#define MACRLC_UL_HARQ_ROUND_MAX             "ul_harq_round_max"
#define MACRLC_MIN_GRANT_PRB                 "min_grant_prb"
#define MACRLC_IDENTITY_PM                   "identity_precoding_matrix"
#define MACRLC_BF_METHOD                     "bf_method"
#define MACRLC_BEAM_DURATION                 "beam_duration"
#define MACRLC_BEAMS_PERIOD                  "beams_per_period"
#define MACRLC_SSB_BEAMS_LIST                "ssb_beams"
/* removed, only kept to reject stale config files */
#define MACRLC_ANALOG_BEAMFORMING_REMOVED    "set_analog_beamforming"
#define MACRLC_BEAM_WEIGHTS_LIST_REMOVED     "beam_weights"
#define MACRLC_DBT_FILE                      "dbt_file"
#define MACRLC_PUSCH_RSSI_THRESHOLD          "pusch_RSSI_Threshold"
#define MACRLC_PUCCH_RSSI_THRESHOLD          "pucch_RSSI_Threshold"
#define MACRLC_STATS_MAX_UE                  "stats_max_ue"
#define MACRLC_SPATIAL_STREAM_IDX            "spatial_stream_index"
#define MACRLC_AOA_BEAM_SELECTION "aoa_beam_selection"
#define MACRLC_AOA_BEAM_ANGLES "aoa_beam_angles"
#define MACRLC_UL_MU_MIMO "ul_mu_mimo"
#define MACRLC_UL_MU_MIMO_CORR_THRESHOLD "ul_mu_mimo_corr_threshold"
#define MACRLC_UL_MU_MIMO_PF_BIAS "ul_mu_mimo_pf_bias"
#define MACRLC_UL_MU_MIMO_SRS_MAX_AGE "ul_mu_mimo_srs_max_age_ms"

#define HLP_MACRLC_UL_PRBBLACK "SNR threshold to decide whether a PRB will be blacklisted or not"
#define HLP_MACRLC_DL_BLER_TGT "Target BLER of DL HARQ"
#define HLP_MACRLC_DL_BLER_STEP "Step size for OLLA of DL HARQ"
#define HLP_MACRLC_DL_MIN_MCS "Minimum DL MCS that should be used"
#define HLP_MACRLC_DL_MAX_MCS "Maximum DL MCS that should be used"
#define HLP_MACRLC_UL_BLER_TGT "Target BLER of UL HARQ"
#define HLP_MACRLC_UL_BLER_STEP "Step size for OLLA of UL HARQ"
#define HLP_MACRLC_UL_MIN_MCS "Minimum UL MCS that should be used"
#define HLP_MACRLC_UL_MAX_MCS "Maximum UL MCS that should be used"
#define HLP_MACRLC_DL_HARQ_MAX "Maximum number of DL HARQ rounds"
#define HLP_MACRLC_UL_HARQ_MAX "Maximum number of UL HARQ rounds"
#define HLP_MACRLC_MIN_GRANT_PRB "Minimal Periodic ULSCH Grant PRBs"
#define HLP_MACRLC_IDENTITY_PM "Flag to use only identity matrix in DL precoding"
#define HLP_MACRLC_BF_METHOD \
  "beamforming method: straight-wire (no beamforming), das (beam per logical antenna port), " \
  "predefined (beam IDs signalled to L1), dynamic (SRS-based precoding)"
#define HLP_MACRLC_BEAM_DURATION "number of consecutive slots for a given set of beams"
#define HLP_MACRLC_BEAMS_PERIOD "set of beams that can be simultaneously allocated in a period"
#define HLP_MACRLC_SSB_BEAMS "Beam indices statically allocated to SSB/PRACH, one per transmitted SSB"
#define HLP_MACRLC_DBT_FILE "File path to CSV file to read digital beamforming table"
#define HLP_MACRLC_PUSCH_RSSI_THRESHOLD "Limits PUSCH TPC commands based on RSSI to prevent ADC railing. Value range [-1280, 0], unit 0.1 dBm/dBFS"
#define HLP_MACRLC_PUCCH_RSSI_THRESHOLD "Limits PUCCH TPC commands based on RSSI to prevent ADC railing. Value range [-1280, 0], unit 0.1 dBm/dBFS"
#define HLP_MACRLC_STATS_MAX_UE "Maximum number of UEs before disabling periodical output (0 to disable)"
#define HLP_MACRLC_SPATIAL_STREAM_INDEX "Array of RU antenna ports / eAxCIDs to be used by L1. This may only be applicable for MU-MIMO. Value range [0, 15]"
#define HLP_MACRLC_AOA_BEAM_SELECTION                                                                          \
  "Flag to select the SSB beam from the SRS AoA. Needs at least 2 transmitted SSBs, beamforming, do_SRS, and " \
  "no do_TCI. RSRP does not switch beams when this is set."
#define HLP_MACRLC_AOA_BEAM_ANGLES                                                                        \
  "Optional pointing angle in degrees of each SSB beam, in ssb_beams order (e.g. [0,15,-15]). Must have " \
  "one entry for each transmitted SSB. Default: the beams tile [-90,90] in equal sectors."
#define HLP_MACRLC_UL_MU_MIMO "Enable the uplink MU-MIMO scheduler policy instead of the default proportional-fair one"
#define HLP_MACRLC_UL_MU_MIMO_CORR_THRESHOLD "UL MU-MIMO: maximum SRS channel cross-correlation (0..1) of two UEs to pair them"
#define HLP_MACRLC_UL_MU_MIMO_PF_BIAS "UL MU-MIMO: factor (>= 1) on the proportional-fair weight of paired UEs"
#define HLP_MACRLC_UL_MU_MIMO_SRS_MAX_AGE "UL MU-MIMO: maximum age in ms of an SRS channel estimate used for pairing"

/*-------------------------------------------------------------------------------------------------------------------------------------------------------*/
/*                                            MacRLC  configuration parameters                                                                           */
/*   optname                                            helpstr   paramflags    XXXptr              defXXXval                  type           numelt     */
/*-------------------------------------------------------------------------------------------------------------------------------------------------------*/
// clang-format off
#define MACRLCPARAMS_DESC { \
  {MACRLC_TRANSPORT_N_PREFERENCE,      NULL,                     0, .strptr=NULL, .defstrval="local_L1",      TYPE_STRING,  0}, \
  {MACRLC_LOCAL_N_ADDRESS,             NULL,                     0, .strptr=NULL, .defstrval="127.0.0.1",     TYPE_STRING,  0}, \
  {MACRLC_REMOTE_N_ADDRESS,            NULL,                     0, .uptr=NULL,   .defstrval="127.0.0.2",     TYPE_STRING,  0}, \
  {MACRLC_LOCAL_N_PORTD,               NULL,                     0, .uptr=NULL,   .defintval=50011,           TYPE_UINT,    0}, \
  {MACRLC_REMOTE_N_PORTD,              NULL,                     0, .uptr=NULL,   .defintval=50011,           TYPE_UINT,    0}, \
  {MACRLC_TRANSPORT_S_PREFERENCE,      NULL,                     0, .strptr=NULL, .defstrval="local_RRC",     TYPE_STRING,  0}, \
  {MACRLC_LOCAL_S_ADDRESS,             NULL,                     0, .uptr=NULL,   .defstrval="127.0.0.1",     TYPE_STRING,  0}, \
  {MACRLC_REMOTE_S_ADDRESS,            NULL,                     0, .uptr=NULL,   .defstrval="127.0.0.2",     TYPE_STRING,  0}, \
  {MACRLC_LOCAL_S_PORTC,               NULL,                     0, .uptr=NULL,   .defintval=50020,           TYPE_UINT,    0}, \
  {MACRLC_LOCAL_S_PORTD,               NULL,                     0, .uptr=NULL,   .defintval=50021,           TYPE_UINT,    0}, \
  {MACRLC_ULSCH_MAX_FRAME_INACTIVITY,  NULL,                     0, .uptr=NULL,   .defintval=10,              TYPE_UINT,    0}, \
  {MACRLC_PUSCHTARGETSNRX10,           NULL,                     0, .iptr=NULL,   .defintval=200,             TYPE_INT,     0}, \
  {MACRLC_PUCCHTARGETSNRX10,           NULL,                     0, .iptr=NULL,   .defintval=150,             TYPE_INT,     0}, \
  {MACRLC_UL_PRBBLACK_SNR_THRESHOLD,   HLP_MACRLC_UL_PRBBLACK,   0, .iptr=NULL,   .defintval=10,              TYPE_INT,     0}, \
  {MACRLC_PUCCHFAILURETHRES,           NULL,                     0, .iptr=NULL,   .defintval=10,              TYPE_INT,     0}, \
  {MACRLC_PUSCHFAILURETHRES,           NULL,                     0, .iptr=NULL,   .defintval=10,              TYPE_INT,     0}, \
  {MACRLC_DL_BLER_TARGET,              HLP_MACRLC_DL_BLER_TGT,   0, .dblptr=NULL, .defdblval=0.1,             TYPE_DOUBLE,  0}, \
  {MACRLC_DL_BLER_STEP,                HLP_MACRLC_DL_BLER_STEP,  0, .dblptr=NULL, .defdblval=0.2,             TYPE_DOUBLE,  0}, \
  {MACRLC_DL_MIN_MCS,                  HLP_MACRLC_DL_MIN_MCS,    0, .u8ptr=NULL,  .defintval=0,               TYPE_UINT8,   0}, \
  {MACRLC_DL_MAX_MCS,                  HLP_MACRLC_DL_MAX_MCS,    0, .u8ptr=NULL,  .defintval=28,              TYPE_UINT8,   0}, \
  {MACRLC_UL_BLER_TARGET,              HLP_MACRLC_UL_BLER_TGT,   0, .dblptr=NULL, .defdblval=0.1,             TYPE_DOUBLE,  0}, \
  {MACRLC_UL_BLER_STEP,                HLP_MACRLC_UL_BLER_STEP,  0, .dblptr=NULL, .defdblval=0.2,             TYPE_DOUBLE,  0}, \
  {MACRLC_UL_MIN_MCS,                  HLP_MACRLC_UL_MIN_MCS,    0, .u8ptr=NULL,  .defintval=0,               TYPE_UINT8,   0}, \
  {MACRLC_UL_MAX_MCS,                  HLP_MACRLC_UL_MAX_MCS,    0, .u8ptr=NULL,  .defintval=28,              TYPE_UINT8,   0}, \
  {MACRLC_DL_HARQ_ROUND_MAX,           HLP_MACRLC_DL_HARQ_MAX,   0, .u8ptr=NULL,  .defintval=4,               TYPE_UINT8,   0}, \
  {MACRLC_UL_HARQ_ROUND_MAX,           HLP_MACRLC_UL_HARQ_MAX,   0, .u8ptr=NULL,  .defintval=4,               TYPE_UINT8,   0}, \
  {MACRLC_MIN_GRANT_PRB,               HLP_MACRLC_MIN_GRANT_PRB, 0, .u16ptr=NULL, .defintval=5,               TYPE_UINT16,  0}, \
  {MACRLC_IDENTITY_PM,                 HLP_MACRLC_IDENTITY_PM,   PARAMFLAG_BOOL, .u8ptr=NULL, .defintval=0,   TYPE_UINT8,   0}, \
  {MACRLC_LOCAL_N_ADDRESS_F1U,         NULL,                     0, .strptr=NULL, .defstrval=NULL,            TYPE_STRING,  0}, \
  {MACRLC_TRANSPORT_S_SHM_PREFIX,      NULL,                     0, .strptr=NULL, .defstrval="nvipc",         TYPE_STRING,  0}, \
  {MACRLC_TRANSPORT_S_POLL_CORE,       NULL,                     0, .i8ptr=NULL,  .defintval=-1,              TYPE_INT8,    0}, \
  {MACRLC_BF_METHOD,                   HLP_MACRLC_BF_METHOD,     0, .strptr=NULL, .defstrval="straight-wire", TYPE_STRING,  0}, \
  {MACRLC_BEAM_DURATION,               HLP_MACRLC_BEAM_DURATION, 0, .u8ptr=NULL,  .defintval=1,               TYPE_UINT8,   0}, \
  {MACRLC_BEAMS_PERIOD,                HLP_MACRLC_BEAMS_PERIOD,  0, .u8ptr=NULL,  .defintval=1,               TYPE_UINT8,   0}, \
  {MACRLC_SSB_BEAMS_LIST,              HLP_MACRLC_SSB_BEAMS,     0, .iptr=NULL,   .defintarrayval=0,          TYPE_INTARRAY,0}, \
  {MACRLC_DBT_FILE,                    HLP_MACRLC_DBT_FILE,      0, .strptr=NULL, .defstrval=NULL,            TYPE_STRING,  0}, \
  {MACRLC_PUSCH_RSSI_THRESHOLD,        HLP_MACRLC_PUSCH_RSSI_THRESHOLD, \
                                                                               0, .iptr=NULL,   .defintval=0,               TYPE_INT,     0}, \
  {MACRLC_PUCCH_RSSI_THRESHOLD,        HLP_MACRLC_PUCCH_RSSI_THRESHOLD, \
                                                                               0, .iptr=NULL,   .defintval=0,               TYPE_INT,     0}, \
  {MACRLC_STATS_MAX_UE,                HLP_MACRLC_STATS_MAX_UE,  0, .iptr=NULL,   .defintval=8,               TYPE_INT,     0}, \
  {MACRLC_SPATIAL_STREAM_IDX,          HLP_MACRLC_SPATIAL_STREAM_INDEX, \
                                                                               0, .uptr=NULL,   .defintarrayval=0,          TYPE_INTARRAY,0}, \
  {MACRLC_ANALOG_BEAMFORMING_REMOVED,  NULL,                     0, .strptr=NULL, .defstrval=NULL,            TYPE_STRING,  0}, \
  {MACRLC_BEAM_WEIGHTS_LIST_REMOVED,   NULL,                     0, .iptr=NULL,   .defintarrayval=0,          TYPE_INTARRAY,0}, \
  {MACRLC_AOA_BEAM_SELECTION,          HLP_MACRLC_AOA_BEAM_SELECTION, PARAMFLAG_BOOL, .u8ptr=NULL, .defintval=0, TYPE_UINT8, 0}, \
  {MACRLC_AOA_BEAM_ANGLES,             HLP_MACRLC_AOA_BEAM_ANGLES, \
                                                                               0, .iptr=NULL,   .defintarrayval=0,          TYPE_INTARRAY,0}, \
  {MACRLC_UL_MU_MIMO,                  HLP_MACRLC_UL_MU_MIMO,   PARAMFLAG_BOOL, .u8ptr=NULL,  .defintval=0,               TYPE_UINT8,   0}, \
  {MACRLC_UL_MU_MIMO_CORR_THRESHOLD,   HLP_MACRLC_UL_MU_MIMO_CORR_THRESHOLD, \
                                                                               0, .dblptr=NULL, .defdblval=0.7,             TYPE_DOUBLE,  0}, \
  {MACRLC_UL_MU_MIMO_PF_BIAS,          HLP_MACRLC_UL_MU_MIMO_PF_BIAS, \
                                                                               0, .dblptr=NULL, .defdblval=1.5,             TYPE_DOUBLE,  0}, \
  {MACRLC_UL_MU_MIMO_SRS_MAX_AGE,      HLP_MACRLC_UL_MU_MIMO_SRS_MAX_AGE, \
                                                                               0, .iptr=NULL,   .defintval=160,             TYPE_INT,     0}, \
}
// clang-format off

#define MACRLCPARAMS_CHECK { \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s2a = { config_check_dblrange, {0.001, 0.5} } }, /* DL BLER target */ \
  { .s2a = { config_check_dblrange, {0.001, 3.0} } }, /* DL BLER step size */ \
  { .s2 = { config_check_intrange, {0, 31} } }, /* DL min MCS */ \
  { .s2 = { config_check_intrange, {0, 31} } }, /* DL max MCS */ \
  { .s2a = { config_check_dblrange, {0.001, 0.5} } }, /* UL BLER target */ \
  { .s2a = { config_check_dblrange, {0.001, 3.0} } }, /* UL BLER step size */ \
  { .s2 = { config_check_intrange, {0, 31} } }, /* UL min MCS */ \
  { .s2 = { config_check_intrange, {0, 31} } }, /* UL max MCS */ \
  { .s2 = { config_check_intrange, {1, 8} } }, /* DL max HARQ rounds */ \
  { .s2 = { config_check_intrange, {1, 8} } }, /* UL max HARQ rounds */ \
  { .s5 = { NULL } }, \
  { .s2 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s2 = { NULL } }, \
  { .s3a = { config_checkstr_assign_integer, \
             {"straight-wire", "das", "predefined", "dynamic"}, \
             {BF_METHOD_STRAIGHT_WIRE, BF_METHOD_DAS, BF_METHOD_PREDEFINED, BF_METHOD_DYNAMIC}, \
             4 } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s5 = { NULL } }, \
  { .s2 =  { config_check_intrange, {-1280, 0}} }, /* PUSCH RSSI threshold range */ \
  { .s2 =  { config_check_intrange, {-1280, 0}} }, /* PUCCH RSSI threshold range */ \
  { .s5 = { NULL } }, \
  { .s2 = { NULL } }, /* Spatial stream index */ \
  { .s5 = { NULL } }, /* removed set_analog_beamforming */ \
  { .s5 = { NULL } }, /* removed beam_weights */ \
  { .s5 = { NULL } }, /* aoa_beam_selection */ \
  { .s2 = { NULL } }, /* aoa_beam_angles */ \
  { .s5 = { NULL } }, /* UL MU-MIMO enable */ \
  { .s5 = { NULL } }, /* UL MU-MIMO correlation threshold */ \
  { .s5 = { NULL } }, /* UL MU-MIMO PF bias */ \
  { .s2 = { config_check_intrange, {1, 10240}} }, /* UL MU-MIMO SRS max age */ \
}

/*---------------------------------------------------------------------------------------------------------------------------------------------------------*/
#endif
