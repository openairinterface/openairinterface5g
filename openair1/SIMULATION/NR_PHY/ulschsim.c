/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
*/

#include <string.h>
#include <math.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include "common/config/config_userapi.h"
#include "common/utils/load_module_shlib.h"
#include "common/utils/LOG/log.h"
#include "common/ran_context.h"
#include "PHY/defs_nr_common.h"
#include "PHY/defs_nr_UE.h"
#include "PHY/defs_gNB.h"
#include "PHY/CODING/nrLDPC_coding/nrLDPC_coding_interface.h"
#include "PHY/INIT/nr_phy_init.h"
#include "PHY/NR_TRANSPORT/nr_ulsch.h"
#include "PHY/NR_UE_TRANSPORT/nr_transport_proto_ue.h"
#include "SCHED_NR/sched_nr.h"
#include "openair1/SIMULATION/TOOLS/sim.h"
#include "openair1/SIMULATION/NR_PHY/nr_unitary_defs.h"
#include "openair2/LAYER2/NR_MAC_COMMON/nr_mac_common.h"
#include "executables/nr-uesoftmodem.h"
#include "nfapi/oai_integration/vendor_ext.h"
#include "bits.h"
#include "nfapi/open-nFAPI/fapi/inc/nr_fapi_p5_utils.h"
#include "PHY/nr_phy_common/inc/nr_phy_common.h"

//#define DEBUG_NR_ULSCHSIM

RAN_CONTEXT_t RC;

static softmodem_params_t softmodem_params;
softmodem_params_t *get_softmodem_params(void) {
  return &softmodem_params;
}
void init_downlink_harq_status(NR_DL_UE_HARQ_t *dl_harq) {}
NR_IF_Module_t *NR_IF_Module_init(int Mod_id)
{
  return (NULL);
}

// needed for some functions
uint16_t n_rnti = 0x1234;

nrUE_params_t nrUE_params;

nrUE_params_t *get_nrUE_params(void) {
  return &nrUE_params;
}

configmodule_interface_t *uniqCfg = NULL;
int main(int argc, char **argv)
{
  stop = false;
  __attribute__((unused)) struct sigaction oldaction;
  sigaction(SIGINT, &sigint_action, &oldaction);

  int i;
  double SNR, snr0 = -2.0, snr1 = 2.0, SNR_lin;
  double snr_step = 0.1;
  uint8_t snr1set = 0;
  FILE *output_fd = NULL;
  int trial, n_trials = 1, n_errors = 0, n_false_positive = 0;
  uint8_t n_tx = 1, n_rx = 1, nb_codewords = 1;
  uint16_t Nid_cell = 0;
  channel_desc_t *gNB2UE;
  uint8_t extended_prefix_flag = 0;
  FILE *input_fd = NULL;
  SCM_t channel_model = AWGN;  //Rayleigh1_anticorr;
  uint16_t N_RB_DL = 106, N_RB_UL = 106, mu = 1;
  int frame = 0, subframe = 0;
  NR_DL_FRAME_PARMS *frame_parms;
  double sigma;
  unsigned char qbits = 8;
  int loglvl = OAILOG_WARNING;
  uint64_t SSB_positions=0x01;
  uint16_t nb_symb_sch = 12;
  uint16_t nb_rb = 50;
  uint8_t Imcs = 9;
  uint8_t Nl = 1;
  uint8_t max_ldpc_iterations = 6;
  uint8_t mcs_table = 0;
  int nb_tb = 1; // transport blocks decoded together in one decoder call
  int n_threads = 0; // thread pool threads, 0: decoding in the calling thread
  int alt_mcs = -1, alt_nb_rb = 0; // -A: second PUSCH, in every other trial
  bool lbrm = false; // -L: limited buffer rate matching

  double DS_TDL = .03;

  if ((uniqCfg = load_configmodule(argc, argv, CONFIG_ENABLECMDLINEONLY)) == 0) {
    fprintf(stderr, "configuration module init failed\n");
    return -1;
  }

  randominit();

  int c;
  while ((c = getopt(argc, argv, "--:O:hg:n:s:S:py:z:M:N:R:F:m:l:q:r:W:I:T:C:A:L")) != -1) {
    /* ignore long options starting with '--', option '-O' and their arguments that are handled by configmodule */
    /* with this opstring getopt returns 1 for non-option arguments, refer to 'man 3 getopt' */
    if (c == 1 || c == '-' || c == 'O')
      continue;

    switch (c) {

      case 'g':
        switch ((char) *optarg) {
          case 'A':
            channel_model = SCM_A;
            break;

          case 'B':
            channel_model = SCM_B;
            break;

          case 'C':
            channel_model = SCM_C;
            break;

          case 'D':
            channel_model = SCM_D;
            break;

          case 'E':
            channel_model = EPA;
            break;

          case 'F':
            channel_model = EVA;
            break;

          case 'G':
            channel_model = ETU;
            break;

          default:
            printf("Unsupported channel model! Exiting.\n");
            exit(-1);
        }

        break;

      case 'n':
        n_trials = atoi(optarg);
#ifdef DEBUG_NR_ULSCHSIM
        printf("n_trials (-n) = %d\n", n_trials);
#endif
        break;

      case 's':
        snr0 = atof(optarg);
#ifdef DEBUG_NR_ULSCHSIM
        printf("Setting SNR0 to %f\n", snr0);
#endif
        break;

      case 'S':
        snr1 = atof(optarg);
        snr1set = 1;
#ifdef DEBUG_NR_ULSCHSIM
        printf("Setting SNR1 to %f\n", snr1);
#endif
        break;

      case 'p':
        extended_prefix_flag = 1;
        break;

      case 'y':
        n_tx = atoi(optarg);

        if ((n_tx == 0) || (n_tx > 4)) {
          printf("Unsupported number of TX antennas %d. Exiting.\n", n_tx);
          exit(-1);
        }

        break;

      case 'z':
        n_rx = atoi(optarg);

        if ((n_rx == 0) || (n_rx > 4)) {
          printf("Unsupported number of RX antennas %d. Exiting.\n", n_rx);
          exit(-1);
        }

        break;

      case 'M':
        SSB_positions = atoi(optarg);
        break;

      case 'N':
        Nid_cell = atoi(optarg);
        break;

      case 'R':
        N_RB_UL = atoi(optarg);
#ifdef DEBUG_NR_ULSCHSIM
        printf("N_RB_UL (-R) = %d\n", N_RB_UL);
#endif
        break;

      case 'F':
        input_fd = fopen(optarg, "r");

        if (input_fd == NULL) {
            printf("Problem with filename %s. Exiting.\n", optarg);
            exit(-1);
        }

        break;

      case 'W':
        Nl = atoi(optarg);
      break;

      case 'm':
        Imcs = atoi(optarg);
#ifdef DEBUG_NR_ULSCHSIM
        printf("Imcs (-m) = %d\n", Imcs);
#endif
        break;

      case 'l':
        nb_symb_sch = atoi(optarg);
        break;

      case 'I':
        max_ldpc_iterations = atoi(optarg);
        break;

      case 'T':
        nb_tb = atoi(optarg);
        break;

      case 'C':
        n_threads = atoi(optarg);
        break;

      case 'A':
        AssertFatal(sscanf(optarg, "%d,%d", &alt_mcs, &alt_nb_rb) >= 1 && alt_mcs >= 0, "-A %s: <MCS>[,<RBs>]\n", optarg);
        break;

      case 'L':
        lbrm = true;
        break;

      case 'q':
        mcs_table = atoi(optarg);
        break;

      case 'r':
        nb_rb = atoi(optarg);
        break;

      case '?':
        printf("Unknown option or missing argument: -%c\n", optopt);
      case 'h':
      default:
        printf(
            "%s -h(elp) -g channel_model -n n_frames -s snr0 -S snr1 -p(extended_prefix) -y TXant -z RXant -M -N cell_id -R -F "
            "input_filename -m -l -r\n",
            argv[0]);
        printf("-A <MCS>[,<RBs>] Second PUSCH (RBs default: -r), in every other trial; the BLER of each is printed\n");
        printf("-C Number of threads of the thread pool (default 0: decoding in the calling thread)\n");
        printf("-F Input filename (.txt format) for RX conformance testing\n");
        printf(
            "-g [A,B,C,D,E,F,G] Use 3GPP SCM (A,B,C,D) or 36-101 (E-EPA,F-EVA,G-ETU) models (ignores delay spread and Ricean "
            "factor)\n");
        printf("-h This message\n");
        printf("-I Maximum LDPC decoder iterations\n");
        printf("-l number of symbol\n");
        printf("-L Limited buffer rate matching, TBS_LBRM from -R, -W and -q (TS 38.212 5.4.2.1)\n");
        printf("-m MCS\n");
        printf("-M Multiple SSB positions in burst\n");
        printf("-n Number of frames to simulate\n");
        printf("-N Nid_cell\n");
        printf("-p Use extended prefix mode\n");
        printf("-r number of RB\n");
        printf("-R N_RB_UL\n");
        printf("-s Starting SNR, runs from SNR0 to SNR0 + 5 dB.  If n_frames is 1 then just SNR is simulated\n");
        printf("-S Ending SNR, runs from SNR0 to SNR1\n");
        printf("-T Number of transport blocks per decoder call, each with its own noise (default 1). With more than one,\n");
        printf("   they are also decoded one per call: decoding times compared, exit status 1 if the results differ\n");
        printf("-W number of layer\n");
        printf("-y Number of TX antennas used in eNB\n");
        printf("-z Number of RX antennas used in UE\n");
        exit(-1);
        break;
    }
  }

  logInit();
  set_glog(loglvl);

  if (snr1set == 0)
    snr1 = snr0 + 10;

  gNB2UE = new_channel_desc_scm(n_tx,
                                n_rx,
                                channel_model,
                                61.44e6, //N_RB2sampling_rate(N_RB_DL),
                                0,
                                40e6, //N_RB2channel_bandwidth(N_RB_DL),
                                DS_TDL,
                                0.0,
                                CORR_LEVEL_LOW,
                                0,
                                0,
                                0,
                                0);

  if (gNB2UE == NULL) {
    printf("Problem generating channel model. Exiting.\n");
    exit(-1);
  }

  RC.gNB = malloc_or_fail(sizeof(PHY_VARS_gNB *));
  RC.gNB[0] = calloc_or_fail(1, sizeof(PHY_VARS_gNB));
  PHY_VARS_gNB *gNB = RC.gNB[0];

  initFloatingCoresTpool(n_threads, &gNB->threadPool, false, "gNB-tpool");
  frame_parms = &gNB->frame_parms; //to be initialized I suppose (maybe not necessary for PBCH)
  frame_parms->N_RB_DL = N_RB_DL;
  frame_parms->N_RB_UL = N_RB_UL;
  frame_parms->Ncp = extended_prefix_flag ? NR_EXTENDED : NR_NORMAL;
  gNB->max_ldpc_iterations = max_ldpc_iterations;

  crcTableInit();

  memcpy(&gNB->frame_parms, frame_parms, sizeof(NR_DL_FRAME_PARMS));

  gNB->frame_parms.nb_antennas_tx = 1;
  gNB->frame_parms.nb_antennas_rx = n_rx;

  nr_phy_config_request_sim(gNB, N_RB_UL, N_RB_UL, mu, Nid_cell, SSB_positions);
  // TDD configuration
  gNB->gNB_config.tdd_table.tdd_period.value = 6;
  do_tdd_config_sim(gNB, mu);

  phy_init_nr_gNB(gNB);

  //configure UE
  PHY_VARS_NR_UE *UE = calloc_or_fail(1, sizeof(*UE));
  memcpy(&UE->frame_parms, frame_parms, sizeof(NR_DL_FRAME_PARMS));

  UE->frame_parms.nb_antennas_tx = n_tx;
  UE->frame_parms.nb_antennas_rx = 1;
  UE->nrLDPC_coding_interface = gNB->nrLDPC_coding_interface;

  if (init_nr_ue_signal(UE, 1) != 0) {
    printf("Error at UE NR initialisation.\n");
    exit(-1);
  }

  nr_init_ul_harq_processes(UE->ul_harq_processes, NR_MAX_HARQ_PROCESSES, UE->frame_parms.N_RB_UL, UE->frame_parms.nb_antennas_tx);

  initFloatingCoresTpool(1, &nrUE_params.Tpool, false, "UE-tpool");

  unsigned char harq_pid = 0;
  unsigned int TBS = 8424;
  unsigned int available_bits;
  uint8_t nb_re_dmrs = 6;
  uint8_t length_dmrs = 2;
  uint8_t N_PRB_oh;
  uint16_t N_RE_prime,code_rate;
  unsigned char mod_order;  
  uint8_t rvidx = 0;
  int UE_id = 0;

  NR_gNB_ULSCH_t *ulsch_gNB = &gNB->ulsch[UE_id];
  NR_UL_gNB_HARQ_t *harq_process_gNB = ulsch_gNB->harq_process;
  ulsch_gNB->harq_pid = 0;
  nfapi_nr_pusch_pdu_t *rel15_ul = &harq_process_gNB->ulsch_pdu;

  nr_phy_data_tx_t phy_data = {0};
  NR_UE_ULSCH_t *ulsch_ue = &phy_data.ulsch;

  // PUSCH 0 from -m and -r; with -A a second one, used in every other trial. Each is encoded once, in its own UE HARQ
  // process, so the decoder sees transport blocks with different numbers of code blocks C one after the other. With
  // limited buffer rate matching (-L) their circular buffers differ too: Ncb = min(N, 3 TBS_LBRM / (2 C)) (TS 38.212
  // §5.4.2.1).
  typedef struct {
    int mcs, nb_rb;
    unsigned int G, TBS;
    nfapi_nr_pusch_pdu_t pdu; // gNB side
    NR_UL_UE_HARQ_t *ue_harq; // encoder output f
    int n_tb, n_errors; // per SNR
  } ulschsim_pusch_t;
  const int nb_pusch = alt_mcs >= 0 ? 2 : 1;
  ulschsim_pusch_t pusch[2] = {{.mcs = Imcs, .nb_rb = nb_rb}, {.mcs = alt_mcs, .nb_rb = alt_nb_rb > 0 ? alt_nb_rb : nb_rb}};
  AssertFatal(nb_pusch == 1 || input_fd == NULL, "-A and -F cannot be combined\n");
  const uint32_t tbslbrm = lbrm ? nr_compute_tbslbrm(mcs_table, N_RB_UL, Nl) : 0;
  unsigned int errors_bit_uncoded = 0;
  unsigned int max_TBS = 0;

  for (int p = 0; p < nb_pusch; p++) {
    Imcs = pusch[p].mcs;
    nb_rb = pusch[p].nb_rb;
    harq_pid = p;
    mod_order = nr_get_Qm_ul(Imcs, mcs_table);
    code_rate = nr_get_code_rate_ul(Imcs, mcs_table);
    available_bits = nr_get_G(nb_rb, nb_symb_sch, nb_re_dmrs, length_dmrs, 0, mod_order, Nl);
    TBS = nr_compute_tbs(mod_order, code_rate, nb_rb, nb_symb_sch, nb_re_dmrs * length_dmrs, 0, 0, Nl);
    printf("\nPUSCH %d: MCS %d, %d RBs, available bits %u TBS %u mod_order %d, TBS_LBRM %u\n",
           p,
           Imcs,
           nb_rb,
           available_bits,
           TBS,
           mod_order,
           tbslbrm);

    /////////// setting rel15_ul parameters ///////////
    rel15_ul->rb_size = nb_rb;
    rel15_ul->nr_of_symbols = nb_symb_sch;
    rel15_ul->qam_mod_order = mod_order;
    rel15_ul->mcs_index = Imcs;
    rel15_ul->pusch_data.rv_index = rvidx;
    rel15_ul->ul_dmrs_symb_pos = nb_re_dmrs;
    rel15_ul->dmrs_config_type = pusch_dmrs_type1;
    rel15_ul->num_dmrs_cdm_grps_no_data = 1;
    rel15_ul->nrOfLayers = Nl;
    rel15_ul->target_code_rate = code_rate;
    rel15_ul->pusch_data.tb_size = TBS >> 3;
    rel15_ul->maintenance_parms_v3.ldpcBaseGraph = get_BG(TBS, code_rate);
    rel15_ul->maintenance_parms_v3.tbSizeLbrmBytes = tbslbrm;
    int bits = count_bits64_with_mask(rel15_ul->ul_dmrs_symb_pos, rel15_ul->start_symbol_index, rel15_ul->nr_of_symbols);
    AssertFatal(length_dmrs == bits, "length_dmrs %d bits %d\n", length_dmrs, bits);
    rel15_ul->pdu_bit_map = PUSCH_PDU_BITMAP_PUSCH_DATA;
    ///////////////////////////////////////////////////

    /////////////////////////[adk] preparing UL harq_process parameters/////////////////////////
    ///////////
    NR_UL_UE_HARQ_t *harq_process_ul_ue = &UE->ul_harq_processes[harq_pid];
    DevAssert(harq_process_ul_ue);

    N_PRB_oh = 0; // higher layer (RRC) parameter xOverhead in PUSCH-ServingCellConfig
    N_RE_prime = NR_NB_SC_PER_RB * nb_symb_sch - nb_re_dmrs - N_PRB_oh;

    ulsch_ue->pusch_pdu.rnti = n_rnti;
    ulsch_ue->pusch_pdu.mcs_table = mcs_table;
    ulsch_ue->pusch_pdu.mcs_index = Imcs;
    ulsch_ue->pusch_pdu.nrOfLayers = Nl;
    ulsch_ue->pusch_pdu.rb_size = nb_rb;
    ulsch_ue->pusch_pdu.nr_of_symbols = nb_symb_sch;
    harq_process_ul_ue->num_of_mod_symbols = N_RE_prime * nb_rb * nb_codewords;
    ulsch_ue->pusch_pdu.pusch_data.rv_index = rvidx;
    ulsch_ue->pusch_pdu.pusch_data.tb_size = TBS >> 3;
    ulsch_ue->pusch_pdu.target_code_rate = code_rate;
    ulsch_ue->pusch_pdu.qam_mod_order = mod_order;
    ulsch_ue->pusch_pdu.ldpcBaseGraph = get_BG(TBS, code_rate);
    ulsch_ue->pusch_pdu.tbslbrm = tbslbrm;
    ulsch_ue->pusch_pdu.pusch_data.harq_process_id = harq_pid;
    unsigned char *test_input = harq_process_ul_ue->payload_AB;

    ///////////
    ////////////////////////////////////////////////////////////////////////////////////////////

    for (i = 0; i < TBS / 8; i++)
      test_input[i] = (unsigned char)rand();

#ifdef DEBUG_NR_ULSCHSIM
    for (i = 0; i < TBS / 8; i++)
      printf("test_input[i]=%hhu \n", test_input[i]);
#endif

    /////////////////////////ULSCH coding/////////////////////////
    ///////////
    unsigned int G = available_bits;

    if (input_fd == NULL) {
      uint8_t ULSCH_ids[] = {0};
      const nfapi_nr_ue_pusch_pdu_t *pdu = &ulsch_ue->pusch_pdu;
      nr_ulsch_pre_encoding(harq_process_ul_ue, pdu->pusch_data.tb_size, pdu->nrOfLayers, pdu->ldpcBaseGraph);
      nr_ulsch_encoding(UE, ulsch_ue, 0, 0, &G, 1, ULSCH_ids);
    }
    pusch[p].G = available_bits;
    pusch[p].TBS = TBS;
    pusch[p].pdu = *rel15_ul;
    pusch[p].ue_harq = harq_process_ul_ue;
    max_TBS = max(max_TBS, TBS);
  }

  printf("\n");

  ///////////
  ////////////////////////////////////////////////////////////////////

  // nb_tb transport blocks decoded together: ULSCH 0 to nb_tb - 1, the same PUSCH, each with its own noise. With more than
  // one, each is decoded again alone (one per decoder call): the outcome (CRC passed or not) and the payload of the
  // transport blocks that passed must be the same. The code blocks of a failed transport block are not compared: a decoder
  // may stop decoding them once one has failed, depending on the thread timing.
  const int n_llr = 8 * ((3 * 8 * 6144) + 12);
  AssertFatal(nb_tb >= 1 && nb_tb <= gNB->max_nb_pusch, "-T %d: 1 to %d transport blocks\n", nb_tb, gNB->max_nb_pusch);
  int ulsch_ids[nb_tb];
  for (int k = 0; k < nb_tb; k++) {
    ulsch_ids[k] = k;
    gNB->ulsch[k].harq_pid = 0;
    // the LLRs are written here, not by the PUSCH demodulation that takes them from the gNB slot pool
    alloc_nr_gNB_pusch_llrs(&gNB->pusch_vars[k], n_llr);
  }
  const int max_tb_bytes = max_TBS >> 3;
  uint8_t *b_together = calloc_or_fail(nb_tb, max_tb_bytes);
  bool ok_together[nb_tb];
  int n_mismatch = 0, n_mismatch_total = 0;
  time_stats_t ts_together = {0}, ts_alone = {0};
  if (nb_tb > 1)
    cpu_meas_enabled = 1;

  for (SNR = snr0; SNR < snr1 && !stop; SNR += snr_step) {
    errors_bit_uncoded = 0;
    uint64_t n_bits = 0;
    n_errors = 0;
    n_false_positive = 0;
    n_mismatch = 0;
    for (int p = 0; p < nb_pusch; p++)
      pusch[p].n_tb = pusch[p].n_errors = 0;
    reset_meas(&ts_together);
    reset_meas(&ts_alone);
    SNR_lin = pow(10, SNR / 10.0);
    sigma = 1.0 / sqrt(2 * SNR_lin);

    for (trial = 0; trial < n_trials && !stop; trial++) {
      ulschsim_pusch_t *pu = &pusch[trial % nb_pusch];
      const int tb_bytes = pu->TBS >> 3;
      for (int k = 0; k < nb_tb; k++) {
        gNB->ulsch[k].harq_process->ulsch_pdu = pu->pdu;
        gNB->pusch_vars[k].uci_info.G_ulsch = pu->G;
        int16_t *llr = gNB->pusch_vars[k].ulsch_llrs;
        memset(llr, 0, available_bits * sizeof(int16_t));
        gNB->ulsch[k].harq_process->harq_to_be_cleared = true;
        for (i = 0; i < pu->G; i++) {
          const int bit = (pu->ue_harq->f[i >> 3] >> (i & 7)) & 1;
          llr[i] = quantize(sigma / 4.0 / 4.0, (bit ? -1.0 : 1.0) + sigma * gaussdouble(0.0, 1.0), qbits); // BPSK
          if ((llr[i] < 0) != bit)
            errors_bit_uncoded++;
        }
        n_bits += pu->G;
      }

      start_meas(&ts_together);
      nr_ulsch_decoding(gNB, frame_parms, frame, subframe, ulsch_ids, nb_tb);
      stop_meas(&ts_together);
      for (int k = 0; k < nb_tb; k++) {
        NR_UL_gNB_HARQ_t *harq = gNB->ulsch[k].harq_process;
        ok_together[k] = harq->processedSegments == harq->C;
        pu->n_tb++;
        if (ok_together[k]) {
          if (!check_crc(harq->b, lenWithCrc(1, pu->TBS), crcType(1, pu->TBS)))
            n_false_positive++;
        } else {
          n_errors++;
          pu->n_errors++;
        }
        memcpy(b_together + k * max_tb_bytes, harq->b, tb_bytes);
      }

      for (int k = 0; nb_tb > 1 && k < nb_tb; k++) {
        NR_UL_gNB_HARQ_t *harq = gNB->ulsch[k].harq_process;
        harq->harq_to_be_cleared = true;
        start_meas(&ts_alone);
        nr_ulsch_decoding(gNB, frame_parms, frame, subframe, &ulsch_ids[k], 1);
        stop_meas(&ts_alone);
        const bool ok = harq->processedSegments == harq->C;
        if (ok != ok_together[k] || (ok && memcmp(harq->b, b_together + k * max_tb_bytes, tb_bytes)))
          n_mismatch++;
      }
    }

    const int n_tb = n_trials * nb_tb;
    printf("*****************************************\n");
    printf("SNR %f, uncoded BER %f, BLER %f (false positive %f)\n",
           SNR,
           (float)errors_bit_uncoded / (float)n_bits,
           (float)n_errors / (float)n_tb,
           (float)n_false_positive / (float)n_tb);
    for (int p = 0; nb_pusch > 1 && p < nb_pusch; p++)
      printf("PUSCH %d (MCS %d, %d RBs, TBS %u): BLER %f (%d/%d)\n",
             p,
             pusch[p].mcs,
             pusch[p].nb_rb,
             pusch[p].TBS,
             (float)pusch[p].n_errors / (float)pusch[p].n_tb,
             pusch[p].n_errors,
             pusch[p].n_tb);
    if (nb_tb > 1) {
      const double us_together = get_time_meas_us(&ts_together); // per call of nb_tb transport blocks
      const double us_alone = get_time_meas_us(&ts_alone) * nb_tb; // nb_tb calls of one transport block
      printf(
          "%d TBs per decoder call, %d threads: %.1f us per call (%.0f TB/s); "
          "one TB per call: %.1f us (%.0f TB/s); speedup %.2f\n",
          nb_tb,
          n_threads,
          us_together,
          nb_tb * 1e6 / us_together,
          us_alone,
          nb_tb * 1e6 / us_alone,
          us_alone / us_together);
      printf("%d of %d TBs decoded differently in one call and one per call\n", n_mismatch, n_tb);
    }
    printf("*****************************************\n");
    printf("\n");
    n_mismatch_total += n_mismatch;

    if (n_errors == 0) {
      printf("PUSCH test OK\n");
      printf("\n");
      break;
    }
    printf("\n");
  }
  free(b_together);

  abortTpool(&nrUE_params.Tpool);

  free_nr_ue_ul_harq(UE->ul_harq_processes, NR_MAX_HARQ_PROCESSES, UE->frame_parms.N_RB_UL, UE->frame_parms.nb_antennas_tx);

  free_config_request(&gNB->gNB_config);

  term_nr_ue_signal(UE);
  free(UE);

  abortTpool(&gNB->threadPool);
  for (int k = 0; k < nb_tb; k++)
    free_nr_gNB_pusch_llrs(&gNB->pusch_vars[k]);
  phy_free_nr_gNB(gNB);
  free(RC.gNB[0]);
  free(RC.gNB);

  free_channel_desc_scm(gNB2UE);

  if (output_fd)
    fclose(output_fd);

  if (input_fd)
    fclose(input_fd);

  loader_reset();
  logTerm();

  // 1, not the error count: exit statuses wrap around at 256, and the physim runner (RunTimedTest.cmake) takes any status
  // containing a 0 digit for success
  return n_mismatch_total > 0 || n_errors > 0 ? 1 : 0;
}
