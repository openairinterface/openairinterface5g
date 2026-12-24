/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include <stdio.h>
#include "oran_isolate.h"
#include "oran-init.h"
#include "xran_fh_o_du.h"
#include "xran_sync_api.h"

#include "common/utils/LOG/log.h"
#include "openair1/PHY/defs_gNB.h"
#include "openair1/PHY/nr_phy_common/inc/nr_phy_meas.h" // START_MEAS_FULL_SLOT
#include "oaioran.h"
#include "oran-config.h"
#include "radio/COMMON/gnb_fhi72_if.h"

#include "common/ran_context.h"
#include "common/utils/fsn.h"
#include "common/utils/threadPool/task_ans.h"
#include "common/utils/system.h"
#include "executables/softmodem-common.h"
#include "executables/nr-softmodem.h" // ru_push_tx_job(), wait_free_rx_tti()

// include the following file for VERSIONX, version of xran lib, to print it during
// startup. Only relevant for printing, if it ever makes problem, remove this
// line and the use of VERSIONX further below. It is relative to phy/fhi_lib/lib/api
#include "../../app/src/common.h"

#ifdef OAI_MPLANE
#include "mplane/init-mplane.h"
#include "mplane/connect-mplane.h"
#endif

/* fh_init/fh_config are kept until trx_oran_start() initializes xran from the FH thread */
typedef struct {
  void *oran_priv;
  void *mplane_priv;
  struct xran_fh_init fh_init;
  struct xran_fh_config fh_config[XRAN_PORTS_NUM];
} oran_eth_state_t;

/* Must be called from the FH thread, pinned to its final core */
static int trx_oran_start(oran_eth_state_t *s)
{
  LOG_I(HW, "Initializing O-RAN 7.2 FH interface through xran library (compiled against headers of %s)\n", VERSIONX);
  s->oran_priv = oai_oran_initialize(&s->fh_init, s->fh_config);
  AssertFatal(s->oran_priv != NULL, "can not initialize fronthaul");

  printf("ORAN: %s\n", __FUNCTION__);

  // Start ORAN
  if (xran_timingsource_start() != 0) {
    printf("%s:%d:%s: Start timing source failed ... Exit\n", __FILE__, __LINE__, __FUNCTION__);
    exit(1);
  } else {
    printf("Start timing source. Done\n");
  }

  if (xran_start_worker_threads() != 0) {
    printf("%s:%d:%s: Start worker thread failed ... Exit\n", __FILE__, __LINE__, __FUNCTION__);
    exit(1);
  } else {
    printf("Start worker thread. Done\n");
  }

  xran_mem_mgr_leak_detector_display(0);

  for (int32_t port_id = 0; port_id < s->fh_init.xran_ports; port_id++) {
    if (xran_start(((void **)s->oran_priv)[port_id]) != 0) {
      printf("%s:%d:%s: Start ORAN port ID %d failed ... Exit\n", __FILE__, __LINE__, __FUNCTION__, port_id);
      exit(1);
    }
  }

  printf("Start ORAN. Done\n");

  for (int32_t port_id = 0; port_id < s->fh_init.xran_ports; port_id++) {
    for (int32_t cc_id = 0; cc_id < s->fh_config[port_id].nCC; cc_id++) {
      if (xran_activate_cc(port_id, cc_id) != 0) {
        printf("%s:%d:%s: Activate CC failed ... Exit\n", __FILE__, __LINE__, __FUNCTION__);
        exit(1);
      } else {
        printf("Activate CC. Done\n");
      }
    }
  }

  return 0;
}

static void trx_oran_end(oran_eth_state_t *s)
{
  printf("ORAN: %s\n", __FUNCTION__);
  xran_shutdown(s->oran_priv);
  for (int32_t port_id = 0; port_id < s->fh_init.xran_ports; port_id++) {
    xran_close(((void **)s->oran_priv)[port_id]);
  }
  xran_cleanup();
  xran_mem_mgr_leak_detector_destroy();
}

static int trx_oran_stop(oran_eth_state_t *s)
{
  printf("ORAN: %s\n", __FUNCTION__);

  for (int32_t port_id = 0; port_id < s->fh_init.xran_ports; port_id++) {
    for (int32_t cc_id = 0; cc_id < s->fh_config[port_id].nCC; cc_id++) {
      xran_deactivate_cc(port_id, cc_id);
    }
  }

  xran_timingsource_stop();

  for (int32_t port_id = 0; port_id < s->fh_init.xran_ports; port_id++) {
    xran_stop(((void **)s->oran_priv)[port_id]);
  }

#ifdef OAI_MPLANE
  printf("[MPLANE] Stopping M-plane.\n");
  disconnect_mplane(s->mplane_priv);
  free(s->mplane_priv);
#endif
  return (0);
}

static int trx_oran_get_stats(oran_eth_state_t *s)
{
  (void)s;
  uint64_t total_time, used_time;
  uint32_t num_core_used, core_used[64];
  uint32_t ret = xran_get_time_stats(&total_time, &used_time, &num_core_used, &core_used[0], 0);
  if (ret == 0)
    LOG_I(HW, "xran_get_time_stats(): total thread time %ld, total time essential tasks %ld, num cores used %d\n", total_time, used_time, num_core_used);
  printf("ORAN: %s\n", __FUNCTION__);
  return (0);
}

static void oran_cp(split7_config_t *s7cfg, uint16_t **beam_id, int frame, int slot)
{
  int ret;

  const struct xran_fh_init *fh_init = get_xran_fh_init();

  // UL slot
  if (SLOT_HAS_UL(s7cfg->slot_dir[slot])) {
    START_MEAS_FULL_SLOT(&s7cfg->ul_cp, s7cfg->slot_dir[slot], NR_UPLINK_SLOT);
    for (uint16_t cc_id = 0; cc_id < 1 /*nSectorNum*/; cc_id++) { // OAI does not support multiple CC yet.
      for (int xran_port = 0; xran_port < fh_init->xran_ports; xran_port++) {
        oran_buf_list_t *bufs = get_xran_buffers(xran_port);
        const struct xran_fh_config *fh_cfg = get_xran_fh_config(xran_port);
        const int tti = s7cfg->slots_per_frame * frame + slot;

        // Send CP UL
        ret = xran_send_cp_slot(tti, slot, xran_port, fh_cfg->neAxcUl, beam_id, bufs->dstcp);
        if (ret != 0) {
          LOG_W(HW, "[%d.%d] xran_send_cp_slot UL error for xran_port %d\n", frame, slot, xran_port);
        }
      }
    }
    STOP_MEAS_FULL_SLOT(&s7cfg->ul_cp, s7cfg->slot_dir[slot], NR_UPLINK_SLOT);
  }

  // DL slot
  if (SLOT_HAS_DL(s7cfg->slot_dir[slot])) {
    START_MEAS_FULL_SLOT(&s7cfg->dl_cp, s7cfg->slot_dir[slot], NR_DOWNLINK_SLOT);
    for (uint16_t cc_id = 0; cc_id < 1 /*nSectorNum*/; cc_id++) { // OAI does not support multiple CC yet.
      for (int xran_port = 0; xran_port < fh_init->xran_ports; xran_port++) {
        oran_buf_list_t *bufs = get_xran_buffers(xran_port);
        const struct xran_fh_config *fh_cfg = get_xran_fh_config(xran_port);
        const int tti = s7cfg->slots_per_frame * frame + slot;

        // Send CP DL
        ret = xran_send_cp_slot(tti, slot, xran_port, fh_cfg->neAxc, beam_id, bufs->srccp);
        if (ret != 0) {
          LOG_W(HW, "[%d.%d] xran_send_cp_slot DL error for xran_port %d\n", frame, slot, xran_port);
        }
      }
    }
    STOP_MEAS_FULL_SLOT(&s7cfg->dl_cp, s7cfg->slot_dir[slot], NR_DOWNLINK_SLOT);
  }
}

typedef struct {
  task_ans_t *ans;
  int fft_size;
  c16_t *txdataF_ant;
  struct xran_buffer_list *srccp, *src; // of this antenna and slot
} dl_up_job_t;

static void dl_up_task(void *arg)
{
  dl_up_job_t *j = arg;
  xran_fh_tx_send_slot_ant(j->fft_size, j->txdataF_ant, j->srccp, j->src);
  completed_task_ans(j->ans);
}

/* one task per (xran port, antenna) on the RU thread pool, the last one on this thread */
static void oran_dl_up(split7_config_t *s7cfg, c16_t **txdataF, int frame, int slot)
{
  const struct xran_fh_init *fh_init = get_xran_fh_init();
  const int buf_id = (s7cfg->slots_per_frame * frame + slot) % XRAN_N_FE_BUF_LEN;

  START_MEAS_FULL_SLOT(&s7cfg->dl_up, s7cfg->slot_dir[slot], NR_DOWNLINK_SLOT);
  // OAI does not support multiple CC yet
  dl_up_job_t jobs[XRAN_PORTS_NUM * XRAN_MAX_ANTENNA_NR];
  int num_jobs = 0;
  for (int xran_port = 0; xran_port < fh_init->xran_ports; xran_port++) {
    const struct xran_fh_config *fh_cfg = get_xran_fh_config(xran_port);
    oran_buf_list_t *bufs = get_xran_buffers(xran_port);
    const int fft_size = 1 << fh_cfg->perMu[fh_cfg->mu_number[0]].nDLFftSize;
    for (int ant_id = 0; ant_id < fh_cfg->neAxc; ant_id++)
      jobs[num_jobs++] = (dl_up_job_t){.srccp = &bufs->srccp[ant_id][buf_id],
                                       .src = &bufs->src[ant_id][buf_id],
                                       .txdataF_ant = txdataF[ant_id + xran_port * fh_cfg->neAxc],
                                       .fft_size = fft_size};
  }

  task_ans_t ans;
  init_task_ans(&ans, num_jobs);
  for (int i = 0; i < num_jobs; i++) {
    jobs[i].ans = &ans;
    pushTpool_batch(s7cfg->tpool, (task_t){.func = dl_up_task, .args = &jobs[i]}, i == num_jobs - 1);
  }
  join_task_ans(&ans);
  STOP_MEAS_FULL_SLOT(&s7cfg->dl_up, s7cfg->slot_dir[slot], NR_DOWNLINK_SLOT);
}

/* Gather xran (and M-plane) configuration; xran is initialized later by trx_oran_start() */
static oran_eth_state_t *oran_fhi72_configure(split7_config_t *s7cfg)
{
  oran_eth_state_t *eth = calloc_or_fail(1, sizeof(*eth));
  struct xran_fh_init *fh_init = &eth->fh_init;
  struct xran_fh_config *fh_config = eth->fh_config;

  bool success = false;
#ifdef OAI_MPLANE
  ru_session_list_t *ru_session_list = calloc(1, sizeof(*ru_session_list));
  assert(ru_session_list != NULL && "Memory exhausted");
  success = init_mplane(ru_session_list);
  AssertFatal(success, "[MPLANE] Cannot initialize M-plane.\n");

  bool ru_configured[ru_session_list->num_rus];
  for (size_t i = 0; i < ru_session_list->num_rus; i++) {
    ru_session_t *ru_session = &ru_session_list->ru_session[i];
    ru_configured[i] = connect_mplane(ru_session);
    if (!ru_configured[i]) {
      continue;
    }
    ru_configured[i] = manage_ru(ru_session, s7cfg, ru_session_list->num_rus);
  }

  bool all_ok = true;
  bool ru_ready[ru_session_list->num_rus];
  for (size_t i = 0; i < ru_session_list->num_rus; i++) {
    if (!ru_configured[i]) {
      MP_LOG_I("RU with IP %s couldn't be configured.\n", ru_session_list->ru_session[i].ru_ip_add);
      all_ok = false;
    }
    ru_ready[i] = false;
  }

  if (!all_ok) {
    disconnect_mplane(ru_session_list);
    AssertFatal(false, "[MPLANE] Stopping M-plane.\n");
  }

  while (true) {
    sleep(1);
    bool all_rus_ready = true;
    for (int i = 0; i < ru_session_list->num_rus; i++) {
      ru_session_t *ru_session = &ru_session_list->ru_session[i];
      if (!ru_ready[i] && ru_session->ru_notif.config_change && !ru_session->ru_notif.rx_carrier_state && !ru_session->ru_notif.tx_carrier_state) {
        MP_LOG_I("RU \"%s\" is now ready.\n", ru_session->ru_ip_add);
        ru_ready[i] = true;
        if (!ru_session->pm_stats.start_up_timing) {
          success = pm_conf(ru_session, "true");
          if (success)
            MP_LOG_I("Sucessfully activated PM after start-up procedure for RU \"%s\".\n", ru_session->ru_ip_add);
        }
      } else {
        all_rus_ready = false;
        break;
      }
    }
    if (all_rus_ready) {
      break;
    }
  }

  eth->mplane_priv = ru_session_list;

  success = get_xran_config(ru_session_list, s7cfg, fh_init, fh_config);
  AssertFatal(success, "[MPLANE] Cannot configure xran with M-plane info.\n");
#else
  success = get_xran_config(NULL, s7cfg, fh_init, fh_config);
  AssertFatal(success, "cannot get configuration for xran\n");
#endif

  oai_xran_slot_sync_init();

  return eth;
}

typedef struct {
  fhi72_transport_t *transport;
  PHY_VARS_gNB *gNB; // for prach_ru_queue/prach_l1rx_queue/ru_push_tx_job
  oran_eth_state_t *eth;
  task_ans_t *xran_ready; // completed once xran (and its DPDK EAL) is initialized
} split7_thread_arg_t;

typedef struct {
  task_ans_t *ans;
  struct xran_buffer_list *dstcp, *prachdstdecomp; // of this antenna and slot
  int fft_size, ant_idx; // ant_idx: antenna index over all xran ports
  int32_t *rxdataF_ant; // slot position of this antenna in rxdataF
  const struct xran_ru_config *ru_conf;
  const struct xran_prach_config *prach_conf;
  int kbar; // see split7_config_t prach_kbar
  int num_prach;
  const prach_item_t **prach; // PRACH items of this slot expected on this xran port
} ul_up_job_t;

static void ul_up_task(void *arg)
{
  ul_up_job_t *j = arg;
  xran_fh_rx_read_slot_ant(j->fft_size, j->dstcp, j->rxdataF_ant);
  // hardcoded to use only the first PRACH occasion
  for (int i = 0; i < j->num_prach; i++) {
    const prach_item_t *p = j->prach[i];
    // [ant_start, ant_start + nb_rx) -> very important when num_beams_period > 0
    const int a = j->ant_idx - p->ant_start;
    if (a < 0 || a >= p->nb_rx)
      continue;
    xran_fh_rx_prach_read_slot_ant(j->ru_conf, j->prach_conf, j->kbar, j->prachdstdecomp, p->prach_buf[a][0]);
  }
  completed_task_ans(j->ans);
}

/* Reads PUSCH and PRACH with one task per (xran port, antenna) on the RU thread pool, the last one
 * on this thread, then hands PRACH to L1. Only this thread consumes prach_ru_queue and produces
 * prach_l1rx_queue. */
static void process_ul_data(int tti, int frame, int slot, PHY_VARS_gNB *gNB, struct xran_fh_init fh_init, struct xran_fh_config *fh_cfg, split7_config_t *s7cfg)
{
  prach_item_t prach[NUMBER_OF_NR_PRACH_MAX];
  int num_prach = 0;
  fsn_t now = {.f = frame, .s = slot, .mu = s7cfg->mu}; // assuming all RUs have the same numerology
  while (num_prach < NUMBER_OF_NR_PRACH_MAX && get_next_nr_prach(&gNB->prach_ru_queue, &now, &prach[num_prach]))
    num_prach++;

  const int buf_id = tti % XRAN_N_FE_BUF_LEN;
  const prach_item_t *port_prach[XRAN_PORTS_NUM][NUMBER_OF_NR_PRACH_MAX];
  ul_up_job_t jobs[XRAN_PORTS_NUM * XRAN_MAX_ANTENNA_NR];
  int num_jobs = 0;
  for (int xran_port = 0; xran_port < fh_init.xran_ports; xran_port++) {
    int num_port_prach = 0;
    for (int i = 0; i < num_prach; i++) {
      // PRACH occasion in a frame if and only if SFN % x == y, TS 38.211 Table 6.3.3.2-2/3/4
      const nr_prach_info_t info = get_prach_info(xran_port);
      const int slots_per_sf = 1 << s7cfg->mu;
      if (frame % info.x == info.y && xran_is_prach_slot(xran_port, slot / slots_per_sf, prach[i].slot % slots_per_sf, s7cfg->mu))
        port_prach[xran_port][num_port_prach++] = &prach[i];
      else
        LOG_W(HW, "[%d.%d] xran_port %d Expected PRACH reception of scheduled slot %d\n", frame, slot, xran_port, prach[i].slot);
    }
    oran_buf_list_t *bufs = get_xran_buffers(xran_port);
    const int nb_ant = fh_cfg[xran_port].neAxcUl;
    const int fft_size = 1 << fh_cfg[xran_port].perMu[s7cfg->mu].nULFftSize;
    // same slot position in the RU_RX_SLOT_DEPTH ring as the L1 readers (e.g. nr_ulsch_demodulation.c)
    const int slot_offset = (slot % RU_RX_SLOT_DEPTH) * XRAN_NUM_OF_SYMBOL_PER_SLOT * fft_size;
    for (int ant_id = 0; ant_id < nb_ant; ant_id++)
      jobs[num_jobs++] = (ul_up_job_t){.dstcp = &bufs->dstcp[ant_id][buf_id],
                                       .prachdstdecomp = &bufs->prachdstdecomp[ant_id][buf_id],
                                       .fft_size = fft_size,
                                       .ant_idx = ant_id + xran_port * nb_ant,
                                       .rxdataF_ant = s7cfg->rxdataF[ant_id + xran_port * nb_ant] + slot_offset,
                                       .ru_conf = &fh_cfg[xran_port].ru_conf,
                                       .prach_conf = &fh_cfg[xran_port].perMu[s7cfg->mu].prach_conf,
                                       .kbar = s7cfg->prach_kbar,
                                       .num_prach = num_port_prach,
                                       .prach = port_prach[xran_port]};
  }

  task_ans_t ans;
  init_task_ans(&ans, num_jobs);
  for (int i = 0; i < num_jobs; i++) {
    jobs[i].ans = &ans;
    pushTpool_batch(s7cfg->tpool, (task_t){.func = ul_up_task, .args = &jobs[i]}, i == num_jobs - 1);
  }
  join_task_ans(&ans);

  for (int i = 0; i < num_prach; i++) {
    // prach_l1rx_queue never full: emptied by rx_func() every slot
    bool success = spsc_q_put(&gNB->prach_l1rx_queue, &prach[i], sizeof(prach[i]));
    DevAssert(success);
  }
}

/* @brief split 7.2 FH thread: starts xran, then per slot reads UL data and pushes the TX job.
 * If LDPC offload is used, it will be loaded once xran is ready, and shut down before xran. */
static void *split7_thread(void *param)
{
  split7_thread_arg_t *arg = param;
  fhi72_transport_t *transport = arg->transport;
  split7_config_t *s7cfg = &transport->s7cfg;
  PHY_VARS_gNB *gNB = arg->gNB;
  oran_eth_state_t *eth = arg->eth;
  task_ans_t *xran_ready = arg->xran_ready;
  free(arg);

  // fatal: the loop below blocks on slots signalled by xran
  AssertFatal(trx_oran_start(eth) == 0, "Could not start the O-RAN 7.2 fronthaul\n");
  completed_task_ans(xran_ready);

  wait_sync("split7_thread");

  // xran accepts U-plane and sends C-plane only from an SFN wrap on (tti_to_phy_cb()): drop slots until frame 0, slot 0
  oai_xran_slot_t w;
  do {
    oai_xran_wait_slot(&w);
  } while (!oai_exit && w.tti != 0);
  LOG_I(HW, "SFN wrap: starting UL/DL processing\n");

  // rxdataF slots still being read by L1 (rx_func() releases them through L1_rx_out)
  bool rx_tti_busy[RU_RX_SLOT_DEPTH] = {false};
  while (!oai_exit) {
    oai_xran_slot_t s;
    oai_xran_wait_slot(&s);

    // convert received TTI to (frame,slot) pair
    // note: OAI in split 8 does bitwise operation with 1023;
    // in split 7.2, xran does the same with xran_max_frame
    int frame = s.tti / s7cfg->slots_per_frame;
    int slot = s.tti % s7cfg->slots_per_frame;
    LOG_D(HW, "Processing tti[%d] = frame[%d].slot[%d]\n", s.tti, frame, slot);

    if (SLOT_HAS_UL(s7cfg->slot_dir[slot])) {
      if (!wait_free_rx_tti(&gNB->L1_rx_out, rx_tti_busy, frame, slot))
        break; // L1_rx_out aborted: stopping
      START_MEAS_FULL_SLOT(&s7cfg->ul_up, s7cfg->slot_dir[slot], NR_UPLINK_SLOT);
      process_ul_data(s.tti, frame, slot, gNB, eth->fh_init, eth->fh_config, s7cfg);
      STOP_MEAS_FULL_SLOT(&s7cfg->ul_up, s7cfg->slot_dir[slot], NR_UPLINK_SLOT);
    }

    if ((frame & 0x7f) == 0 && slot == 0) {
      print_fhi_counters(eth->fh_init, eth->fh_config);
    }

    int frame_tx = (slot > s7cfg->slots_per_frame - 1 - s7cfg->sl_ahead) ? (frame + 1) & 1023 : frame;
    int slot_tx = (slot + s7cfg->sl_ahead) % s7cfg->slots_per_frame;

    // no timestamp as 7.2 is a frequency domain interface
    ru_push_tx_job(gNB, frame_tx, slot_tx, frame, slot, 0);
  }

  trx_oran_stop(eth);

  // wait until the L1 threads have stopped, then free LDPC
  notifiedFIFO_elt_t *res;
  while ((res = pullNotifiedFIFO(&gNB->L1_rx_out)) != NULL)
    delNotifiedFIFO_elt(res);
  free_nrLDPC_coding_interface(&gNB->nrLDPC_coding_interface);
  gNB->nrLDPC_coding_interface = (nrLDPC_coding_interface_t){0}; // phy_free_nr_gNB(): nothing left to shut down

  trx_oran_end(eth);
  trx_oran_get_stats(eth);

  LOG_I(HW, "Exiting split7_thread\n");

  return NULL;
}

/* Library entry point (see fhi72_init_t): configures xran, fills gNB->fhi72_transport, spawns split7_thread() */
__attribute__((__visibility__("default"))) int oran_fhi72_init(struct PHY_VARS_gNB_s *gNB)
{
  oran_eth_state_t *eth = oran_fhi72_configure(&gNB->fhi72_transport->s7cfg);

  gNB->fhi72_transport->dl_up = oran_dl_up;
  gNB->fhi72_transport->cp = oran_cp;

  split7_thread_arg_t *arg = calloc_or_fail(1, sizeof(*arg));
  arg->transport = gNB->fhi72_transport;
  arg->gNB = gNB;
  arg->eth = eth;
  task_ans_t xran_ready;
  init_task_ans(&xran_ready, 1);
  arg->xran_ready = &xran_ready;
  threadCreate(&gNB->fhi72_transport->pthread, split7_thread, arg, "split7_thread", eth->fh_init.io_cfg.system_core, OAI_PRIORITY_RT_MAX);

  // very important for a testbed with T2 card because
  // it utilizes DPDK initialized from xran library,
  // => xran init must be finished before returning
  //    to the main thread
  join_task_ans(&xran_ready);

  return 0;
}
