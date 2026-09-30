/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include "gNB_scheduler_ulsch_mu_mimo_policies.h"
#include "LAYER2/NR_MAC_gNB/mac_proto.h"
#include "executables/softmodem-common.h"
#include "common/utils/nr/nr_common.h"
#include "utils.h"
#include <openair2/UTIL/OPT/opt.h>
#include "LAYER2/nr_rlc/nr_rlc_oai_api.h"
#include <math.h>
#include "common/utils/alg/find.h"

// Computes cross correlation coefficient of a UE pair based on the SRS channel estimates
// Currently supports single layer UEs only
static float nr_srs_pair_correlation(const nr_srs_eff_channel_info_t *a, const nr_srs_eff_channel_info_t *b, float threshold)
{
  // Check if the measurements are valid
  if (!a->valid || !b->valid)
    return 1.0f;

  // the metric compares rank-1 channels: a multi-layer UE would need a subspace overlap metric
  if (a->num_layers != 1 || b->num_layers != 1)
    return 1.0f;

  // Check for number of PRGs and receive antennas
  if (a->num_rx != b->num_rx || a->num_prg != b->num_prg) {
    LOG_E(NR_MAC, "SRS geometry mismatch (rx antennas %u/%u, PRGs %u/%u)\n", a->num_rx, b->num_rx, a->num_prg, b->num_prg);
    return 1.0f;
  }

  const int nrx = a->num_rx;
  const int nprg = a->num_prg;
  float rho_max = 0.0f;

  // Compute cross-correlation per PRG
  int num_valid_prg = 0;
  for (int p = 0; p < nprg; p++) {
    int64_t cross_re = 0, cross_im = 0;
    int64_t norm_h_a = 0, norm_h_b = 0;

    for (int r = 0; r < nrx; r++) {
      // layer index is 0: rank 1
      const c16_t h_a = a->h_srs_eff[p][0][r];
      const c16_t h_b = b->h_srs_eff[p][0][r];
      // conj(h_a) * h_b
      cross_re += (int64_t)h_a.r * h_b.r + (int64_t)h_a.i * h_b.i;
      cross_im += (int64_t)h_a.r * h_b.i - (int64_t)h_a.i * h_b.r;
      norm_h_a += (int64_t)h_a.r * h_a.r + (int64_t)h_a.i * h_a.i;
      norm_h_b += (int64_t)h_b.r * h_b.r + (int64_t)h_b.i * h_b.i;
    }

    if (norm_h_a == 0 || norm_h_b == 0)
      continue;

    num_valid_prg++;

    //       || h_a^H * h_b ||
    // rho = -----------------
    //       ||h_a|| * ||h_b||
    const float numerator = (float)cross_re * cross_re + (float)cross_im * cross_im;
    const float denominator = (float)norm_h_a * norm_h_b;
    const float rho = sqrtf(fminf(numerator / denominator, 1.0f));
    if (rho > rho_max)
      rho_max = rho;

    // Worst-PRG check with early-out: one aligned PRG is enough to reject.
    if (rho_max > threshold)
      return rho_max;
  }

  if (num_valid_prg == 0)
    return 1.0f;

  return rho_max;
}

static bool eq_partner_rnti(const void *value, const void *it)
{
  return *(const rnti_t *)value == ((const nr_mu_orthogonal_partner_t *)it)->partner_rnti;
}

// this UE's cached pairing entry for partner_rnti, NULL if none
static nr_mu_orthogonal_partner_t *nr_mu_list_find(seq_arr_t *list, rnti_t partner_rnti)
{
  elm_arr_t e = find_if(list, &partner_rnti, eq_partner_rnti);
  return e.found ? e.it : NULL;
}

static void nr_mu_list_remove(seq_arr_t *list, rnti_t partner_rnti)
{
  nr_mu_orthogonal_partner_t *p = nr_mu_list_find(list, partner_rnti);
  if (p)
    seq_arr_erase(list, p);
}

// the list is kept sorted by increasing rho: the scheduler takes the first usable partner
static void nr_mu_list_insert_or_update(seq_arr_t *list, const NR_UE_info_t *partner, bool orthogonal, float rho)
{
  nr_mu_list_remove(list, partner->rnti);
  if (!orthogonal)
    return;
  const size_t n = seq_arr_size(list);
  if (n == NR_MU_MIMO_MAX_TRACKED_PARTNERS) {
    // full: keep the most orthogonal partners
    nr_mu_orthogonal_partner_t *last = seq_arr_at(list, n - 1);
    if (rho >= last->rho)
      return;
    seq_arr_erase(list, last);
  }
  nr_mu_orthogonal_partner_t entry = {.partner_rnti = partner->rnti, .partner_uid = partner->uid, .rho = rho};
  seq_arr_push_back(list, &entry, sizeof(entry));
  nr_mu_orthogonal_partner_t *e = seq_arr_front(list);
  int i = seq_arr_size(list) - 1;
  for (; i > 0 && e[i - 1].rho > rho; i--)
    e[i] = e[i - 1];
  e[i] = entry;
}

void nr_mu_update_pair_cache(gNB_MAC_INST *mac, nr_cell_sched_t *cell, NR_UE_info_t *UE)
{
  const int max_age_slots = cell->ul_mu_mimo_srs_max_age_slots;
  const float threshold = cell->radio_config.ul_mu_mimo.corr_threshold;
  NR_UE_sched_ctrl_t *sched_ctrl = &UE->UE_sched_ctrl;
  const nr_srs_eff_channel_info_t *sig = &sched_ctrl->srs_eff_channel_info;

  FOR_EACH_CONNECTED_UE (&mac->UE_info, other) {
    if (other == UE || other->pcell != UE->pcell)
      continue;

    NR_UE_sched_ctrl_t *other_ctrl = &other->UE_sched_ctrl;
    const nr_srs_eff_channel_info_t *other_sig = &other_ctrl->srs_eff_channel_info;

    bool orthogonal = false;
    float rho = 1.0f;
    // the correlation compares two rank-1 channels: a multi-layer UE would need a subspace overlap metric
    if (sig->valid && other_sig->valid && sig->num_layers == 1 && other_sig->num_layers == 1) {
      const int gap = fsn_get_diff(other_sig->time, sig->time);
      // reports too far apart drop the pair: it is used only while both UEs report recently enough
      if (abs(gap) <= max_age_slots) {
        rho = nr_srs_pair_correlation(sig, other_sig, threshold);
        orthogonal = rho < threshold;
      }
    }
    nr_mu_list_insert_or_update(&sched_ctrl->mu_orthogonal_partners, other, orthogonal, rho);
    nr_mu_list_insert_or_update(&other_ctrl->mu_orthogonal_partners, UE, orthogonal, rho);
  }
}

void nr_mu_invalidate_pair_cache(NR_UEs_t *UEs, rnti_t disconnected_rnti)
{
  FOR_EACH_CONNECTED_UE (UEs, other)
    nr_mu_list_remove(&other->UE_sched_ctrl.mu_orthogonal_partners, disconnected_rnti);
}

// Age in slots of an SRS report at the DCI slot being scheduled
static int srs_age_slots(const nr_ul_sched_params_t *params, fsn_t srs_time)
{
  const fsn_t dci_time = {.f = params->dci_frame, .s = params->dci_slot, .mu = srs_time.mu};
  return abs(fsn_get_diff(dci_time, srs_time));
}

static int compare_ul_mu_pf(const nr_ul_candidate_t *ca, const nr_ul_candidate_t *cb)
{
  if (ca->is_retx != cb->is_retx)
    return ca->is_retx ? -1 : 1;
  if (ca->is_retx)
    return (ca->retx_rbSize < cb->retx_rbSize) - (ca->retx_rbSize > cb->retx_rbSize);

  const bool dg_a = needs_default_grant(ca);
  const bool dg_b = needs_default_grant(cb);
  if (dg_a != dg_b)
    return dg_a ? -1 : 1;

  /* most SRs first: see compare_ul_pf()'s identical comment. */
  if (ca->sr_cnt != cb->sr_cnt)
    return (ca->sr_cnt < cb->sr_cnt) - (ca->sr_cnt > cb->sr_cnt);

  /* default grants are all min_rb: nothing else to order them by */
  if (dg_a)
    return 0;

  /* Finally the UEs with data, highest PF weight first (paired UEs get an MU-MIMO bias). */
  const float wa =
      ul_pf_weight(ca->sched_pusch.mcs, ca->mcs_table, ca->sched_pusch.nrOfLayers, ca->avg_throughput) * ca->mu_pf_bias;
  const float wb =
      ul_pf_weight(cb->sched_pusch.mcs, cb->mcs_table, cb->sched_pusch.nrOfLayers, cb->avg_throughput) * cb->mu_pf_bias;
  return (wa < wb) - (wa > wb);
}

static int compare_ul_mu_pf_rb_ptrs(const void *a, const void *b)
{
  const nr_ul_candidate_t *ca = *(const nr_ul_candidate_t *const *)a;
  const nr_ul_candidate_t *cb = *(const nr_ul_candidate_t *const *)b;
  return compare_ul_mu_pf(ca, cb);
}

/* MU eligibility: rank-1, valid SRS not older than the configured maximum age
 * at the scheduled DCI slot: a pair of two eligible UEs is as recent, since the pair is computed again at each
 * SRS report of either UE and dropped when the reports are too far apart.
 * retx/inactive UEs never pair. */
static bool is_mu_eligible(const nr_ul_sched_params_t *params, const nr_ul_candidate_t *c)
{
  if (c->is_retx || needs_default_grant(c))
    return false;
  // single-layer UEs only: the gNB receives a MU-MIMO pair as one 2-layer PUSCH (2-layer MMSE/ML
  // receivers), and the pairing metric compares rank-1 channels
  if (c->sched_pusch.nrOfLayers != 1)
    return false;
  if (c->UE->current_UL_BWP.dci_format != NR_UL_DCI_FORMAT_0_1
      || c->UE->current_UL_BWP.transform_precoding == NR_PUSCH_Config__transformPrecoder_enabled)
    return false;
  const nr_srs_eff_channel_info_t *srs = &c->UE->UE_sched_ctrl.srs_eff_channel_info;
  return srs->valid && srs_age_slots(params, srs->time) <= params->cell->ul_mu_mimo_srs_max_age_slots;
}

// Candidate of a cached partner of a, NULL if the partner is not a candidate or cannot pair with a now
static nr_ul_candidate_t *mu_partner_candidate(const nr_ul_sched_params_t *params,
                                               nr_ul_candidate_t *candidates,
                                               const int cand_idx[MAX_MOBILES_PER_GNB],
                                               const nr_ul_candidate_t *a,
                                               const nr_mu_orthogonal_partner_t *p)
{
  if (p->partner_uid >= MAX_MOBILES_PER_GNB || cand_idx[p->partner_uid] < 0)
    return NULL;
  nr_ul_candidate_t *b = &candidates[cand_idx[p->partner_uid]];
  if (b->skipped || b->scheduled || !is_mu_eligible(params, b))
    return NULL;
  if (a->sched_pusch.nrOfLayers + b->sched_pusch.nrOfLayers > a->UE->UE_sched_ctrl.srs_eff_channel_info.num_rx)
    return NULL;
  return b;
}

// Most orthogonal partner of a that can pair in this slot and is not planned with another UE, NULL if none
static nr_ul_candidate_t *mu_best_free_partner(const nr_ul_sched_params_t *params,
                                               nr_ul_candidate_t *candidates,
                                               const int cand_idx[MAX_MOBILES_PER_GNB],
                                               const nr_ul_candidate_t *a)
{
  // sorted by rho: the first usable partner is the most orthogonal one
  FOR_EACH_SEQ_ARR (const nr_mu_orthogonal_partner_t *, p, &a->UE->UE_sched_ctrl.mu_orthogonal_partners) {
    nr_ul_candidate_t *b = mu_partner_candidate(params, candidates, cand_idx, a, p);
    if (b && !b->mu_planned_partner)
      return b;
  }
  return NULL;
}

static void find_mu_mimo_pairs(const nr_ul_sched_params_t *params,
                               nr_ul_candidate_t *candidates,
                               int n_candidates,
                               const int cand_idx[MAX_MOBILES_PER_GNB])
{
  const nr_mac_config_t *config = &params->cell->radio_config;
  FOR_EACH_CANDIDATE(c, candidates, n_candidates)
  c->mu_planned_partner = NULL;

  // a candidate looks only at its cached orthogonal partners, not at all the other candidates
  FOR_EACH_CANDIDATE(a, candidates, n_candidates)
  {
    if (a->mu_planned_partner || a->skipped || !is_mu_eligible(params, a))
      continue;
    nr_ul_candidate_t *b = mu_best_free_partner(params, candidates, cand_idx, a);
    if (!b)
      continue;
    a->mu_planned_partner = b;
    b->mu_planned_partner = a;
  }

  FOR_EACH_CANDIDATE(c, candidates, n_candidates)
  c->mu_pf_bias = c->mu_planned_partner ? config->ul_mu_mimo.pf_bias : 1.0f;
}

static bool mu_coschedule_partner(const nr_ul_sched_params_t *params,
                                  nr_ul_candidate_t *anchor,
                                  nr_ul_candidate_t *partner,
                                  int rbStart,
                                  int rbSize)
{
  const NR_sched_pusch_t saved_pusch = partner->sched_pusch;
  const uint16_t saved_slbitmap = partner->alloc_slbitmap;

  /* Resource region + DMRS come from the anchor: the partner shares the exact
   * PRBs and sits in the anchor's CDM group on a distinct port. Set these BEFORE
   * the PHR check so it sizes the TB against the config actually transmitted.
   * Do NOT retouch the anchor — already committed against its own overhead. */
  partner->sched_pusch.rbStart = rbStart;
  partner->sched_pusch.rbSize = rbSize;
  partner->sched_pusch.tda_info = anchor->sched_pusch.tda_info;
  partner->sched_pusch.time_domain_allocation = anchor->sched_pusch.time_domain_allocation;
  partner->alloc_slbitmap = anchor->alloc_slbitmap;

  /* alloc_beam_idx already equal — same beam group (ul_rb_alloc is per beam) */

  /* compute dmrs_info from the anchor's tda_info */
  partner->sched_pusch.dmrs_info = get_ul_dmrs_params(params->scc,
                                                      &partner->UE->current_UL_BWP,
                                                      &partner->sched_pusch.tda_info,
                                                      partner->sched_pusch.nrOfLayers,
                                                      anchor->sched_pusch.dmrs_info.dmrs_ports << anchor->sched_pusch.nrOfLayers,
                                                      anchor->sched_pusch.dmrs_info.num_dmrs_cdm_grps_no_data);

  /* Partner's rbSize is locked to the anchor's region — only MCS can drop for
   * power. same_rb_min_mcs holds RBs, walks MCS down; !valid => cannot pair. */
  bool ok = true;
  nr_ul_phr_advice_t advice;
  if (partner->pcmax != 0 && !nr_ul_check_phr(params, partner, rbSize, partner->sched_pusch.mcs, &advice)) {
    ok = advice.same_rb_min_mcs.valid;
    partner->sched_pusch.mcs = advice.same_rb_min_mcs.mcs;
  }
  // partner's own CCE
  if (!ok || !commit_ul_alloc(params, partner)) {
    partner->sched_pusch = saved_pusch;
    partner->alloc_slbitmap = saved_slbitmap;
    return false;
  }

  partner->scheduled = true;
  anchor->mu_cosched_partner = partner;
  partner->mu_cosched_partner = anchor;
  anchor->UE->mac_stats.mu_coscheduled++;
  partner->UE->mac_stats.mu_coscheduled++;

  return true;
}

int nr_ul_pf_mu_mimo(const nr_ul_sched_params_t *params, nr_ul_candidate_t *candidates, int n_candidates)
{
  int n_scheduled = 0;
  const int min_rb = params->min_rb;
  const int max_rbSize = params->n_rb_avail[0]; // BW is the same across all beams, just use beam 0
  DevAssert(max_rbSize >= min_rb);

  // candidate of each UE uid, to find the cached partners of a candidate among the candidates
  int cand_idx[MAX_MOBILES_PER_GNB];
  for (int u = 0; u < MAX_MOBILES_PER_GNB; u++)
    cand_idx[u] = -1;
  for (int i = 0; i < n_candidates; i++)
    if (candidates[i].UE->uid < MAX_MOBILES_PER_GNB)
      cand_idx[candidates[i].UE->uid] = i;
  find_mu_mimo_pairs(params, candidates, n_candidates, cand_idx);

  /* Build pointer array sorted by PF priority: retx, then default grants, then data UEs with highest weight first*/
  nr_ul_candidate_t *order[MAX_MOBILES_PER_GNB];
  int n_active = 0;
  FOR_EACH_CANDIDATE(cand, candidates, n_candidates)
  if (!cand->skipped)
    order[n_active++] = cand;
  qsort(order, n_active, sizeof(*order), compare_ul_mu_pf_rb_ptrs);

  const int dg_budget = params->max_num_ue / 2;
  if (dg_budget == 0)
    LOG_W(NR_MAC,
          "max_num_ue %d leaves no budget for the default grants (max_num_ue / 2 == 0): phase 2 never runs, UEs "
          "waiting for a default grant are served after the UEs with data\n",
          params->max_num_ue);

  /* compare_ul_mu_pf() sorted the candidates into retransmissions, then UEs waiting for a
   * default grant, then UEs with data, so every phase below walks the array on from where the
   * previous one stopped. */
  nr_ul_candidate_t **ue_it = order;
  nr_ul_candidate_t **const ue_end = order + n_active;

  /* Phase 1: HARQ retransmissions (highest priority, exact RBs) */
  for (; ue_it < ue_end && (*ue_it)->is_retx; ue_it++) {
    nr_ul_candidate_t *cand = *ue_it;

    nr_ul_port_select_default(params, cand);

    int rbStart;
    uint16_t *vrb_map = params->vrb_map_UL[cand->alloc_beam_idx];
    int block_len = find_largest_free_block(vrb_map, cand->alloc_slbitmap, cand->bwp_start, cand->bwp_size, &rbStart);
    if (block_len < cand->retx_rbSize)
      continue;

    COMMIT_UL_ALLOC(params, cand, rbStart, cand->retx_rbSize, cand->sched_pusch.mcs, n_scheduled);
  }

  /* Phase 2: default grants (no BSR data, need scheduling for TA/SR), capped at dg_budget */
  for (int n = 0; ue_it < ue_end && needs_default_grant(*ue_it) && n < dg_budget; ue_it++) {
    nr_ul_candidate_t *cand = *ue_it;

    nr_ul_port_select_default(params, cand);

    uint16_t *vrb_map = params->vrb_map_UL[cand->alloc_beam_idx];
    int rbStart;
    int block_len = find_largest_free_block(vrb_map, cand->alloc_slbitmap, cand->bwp_start, cand->bwp_size, &rbStart);
    if (block_len < min_rb)
      continue;

    COMMIT_UL_ALLOC(params, cand, rbStart, min_rb, cand->sched_pusch.mcs, n_scheduled);
    if (cand->scheduled)
      n++;
  }

  /* The UEs the share did not cover are kept for phase 4, in case the UEs with
   * data leave any of the budget unspent. */
  nr_ul_candidate_t **ue_res = ue_it;
  while (ue_it < ue_end && needs_default_grant(*ue_it))
    ue_it++;
  nr_ul_candidate_t **const ue_res_end = ue_it;

  const int n_remain_ue = params->max_num_ue - n_scheduled;

  // Count each pair as a single group, so a co-scheduled pair is charged the RB-fairness share
  // of one allocation, not two.
  int n_paired = 0;
  FOR_EACH_CANDIDATE(cand, candidates, n_candidates)
  if (cand->mu_planned_partner)
    n_paired++;
  const int n_groups = max(1, n_remain_ue - n_paired / 2);
  // share RBs fairly between remaining allocatable groups
  const int n_rb_per_ue = max(min_rb, max_rbSize / n_groups);

  /* Phase 3: New data UEs — PF priority order, count number of RBs required,
   * store number of excess RBs. Check two additional UEs in case the first
   * ones cannot be allocated (DCI alloc fail). This is only necessary because
   * we use type-1 allocate; if we used type-0, we could fix the UEs, then give
   * iteratively the RBs as needed*/
  nr_ul_candidate_t **const ue_data = ue_it;
  uint16_t rbs_ue[MAX_MOBILES_PER_GNB] = {0};
  bool counted[MAX_MOBILES_PER_GNB] = {false};
  int excess_total_rbs = max_rbSize;
  for (int n = 0; ue_it < ue_end && n < n_remain_ue + 2; ue_it++, n++) {
    nr_ul_candidate_t *cand = *ue_it;

    nr_ul_port_select_default(params, cand);

    // calculate the number of RBs that UE would like to have. Power limitation
    // is later
    uint16_t *want = &rbs_ue[ue_it - order];
    *want = ul_needed_rbs(cand, min_rb, max_rbSize);
    if (n < n_remain_ue) {
      // for the first n_remain_ue UEs: account number of RBs
      // so excess RBs not used by some UEs could be given to others.
      // A MU-MIMO partner is co-scheduled on its anchor's RBs
      const bool partner_counted = cand->mu_planned_partner && counted[cand->mu_planned_partner - candidates];
      counted[cand - candidates] = true;
      if (!partner_counted) {
        excess_total_rbs -= min(*want, n_rb_per_ue);
        excess_total_rbs = max(excess_total_rbs, 0);
      }
    }
  }

  /* allocate up to all UEs checked above */
  for (ue_it = ue_data; ue_it < ue_end; ue_it++) {
    nr_ul_candidate_t *cand = *ue_it;
    const int j = ue_it - order;

    /* candidate as its MU-MIMO partner must not give it a second, independent grant. */
    if (cand->scheduled || rbs_ue[j] == 0)
      continue;

    // give every UE its chunk of data. If total_rbs indicates excess RBs, give
    // additionally as appropriate.
    int rb_req = min(rbs_ue[j], n_rb_per_ue);
    int excess_req = max(rbs_ue[j] - rb_req, 0);
    uint8_t mcs = cand->sched_pusch.mcs;
    // check if power is enough for rb_req + excess_req if actually received a
    // PHR (PCmax > 0, otherwise nothing is scheduled)
    nr_ul_phr_advice_t advice;
    if (cand->pcmax != 0 && !nr_ul_check_phr(params, cand, rb_req + excess_req, mcs, &advice)) {
      int lim_rb = advice.max_mcs_min_rb.rbSize;
      if (lim_rb > rb_req) {
        // enough for rb_req, but not excess_req
        excess_req = lim_rb - rb_req;
      } else {
        // not enough for rb_req
        excess_req = 0;
        rb_req = lim_rb;
      }
      mcs = advice.max_mcs_min_rb.mcs;
    }
    if (excess_total_rbs > 0 && excess_req > 0) {
      int excess_ack = min(excess_total_rbs, excess_req);
      rb_req += excess_ack;
      excess_total_rbs -= excess_ack;
      DevAssert(excess_total_rbs >= 0);
    }
    int rbStart, rbSize;
    uint16_t *vrb_map = params->vrb_map_UL[cand->alloc_beam_idx];
    if (!get_rb_alloc(min_rb, rb_req, cand->bwp_start, cand->bwp_size, vrb_map, cand->alloc_slbitmap, &rbStart, &rbSize))
      continue;
    COMMIT_UL_ALLOC(params, cand, rbStart, rbSize, mcs, n_scheduled);

    /* MU-MIMO: co-schedule a partner onto the anchor's RBs, the planned one first. An anchor without a plan
     * tries too: a partner planned with another UE is free again if that pair failed. */
    if (!cand->scheduled || !is_mu_eligible(params, cand))
      continue;
    nr_ul_candidate_t *partner = cand->mu_planned_partner;
    if (partner && !partner->scheduled && mu_coschedule_partner(params, cand, partner, rbStart, rbSize)) {
      n_scheduled++;
      continue;
    }
    // the other partners, most orthogonal first
    FOR_EACH_SEQ_ARR (const nr_mu_orthogonal_partner_t *, p, &cand->UE->UE_sched_ctrl.mu_orthogonal_partners) {
      nr_ul_candidate_t *alt = mu_partner_candidate(params, candidates, cand_idx, cand, p);
      if (alt && alt != partner && mu_coschedule_partner(params, cand, alt, rbStart, rbSize)) {
        n_scheduled++;
        break;
      }
    }
  }

  /* Phase 4: if data requests did not use all DCIs, continue with the default grants phase 2's
   * budget deferred. */
  for (; ue_res < ue_res_end; ue_res++) {
    nr_ul_candidate_t *cand = *ue_res;

    nr_ul_port_select_default(params, cand);

    uint16_t *vrb_map = params->vrb_map_UL[cand->alloc_beam_idx];
    int rbStart;
    int block_len = find_largest_free_block(vrb_map, cand->alloc_slbitmap, cand->bwp_start, cand->bwp_size, &rbStart);
    if (block_len < min_rb)
      continue;

    // min_rb without data. A UE past the UL inactivity limit, or with a small BSR and an SR, can have data: these RBs
    // are left over by the UEs with data, so size the grant for it, within the free block
    const int rbSize = ul_needed_rbs(cand, min_rb, block_len);
    COMMIT_UL_ALLOC(params, cand, rbStart, rbSize, cand->sched_pusch.mcs, n_scheduled);
  }

  return n_scheduled;
}
