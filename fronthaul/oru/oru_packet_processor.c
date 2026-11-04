/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include "common/platform_types.h"
#include "xran_pkt_api.h"
#include "xran_pkt_ext.h"
#include "xran_pkt_bfw.h"
#include "oru_packet_processor.h"
#include "oru_pcap.h"
#include "fh_symbol.h"
#include <rte_byteorder.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdbool.h>
#include <time.h>
#include "assertions.h"
#include "log.h"
#include <rte_ring.h>
#include <rte_spinlock.h>
#include "common/utils/nr/nr_common.h"
#include "byteswap/byteswap16.h"
#include <sys/types.h>
#include <stdatomic.h>

#define PRACH_ERR_LOG_RATELIMIT 10000
#define CPLANE_ERR_LOG_RATELIMIT 10000

#define RATELIMIT(n, block)                                                               \
  do {                                                                                    \
    static _Atomic unsigned long counter = 0;                                             \
    unsigned long current = atomic_fetch_add_explicit(&counter, 1, memory_order_relaxed); \
    if (current % (n) == 0) {                                                             \
      block                                                                               \
    }                                                                                     \
  } while (0)

#define DL_JOB_RING_SIZE 1024
#define UL_JOB_RING_SIZE 1024
#define PRACH_JOB_RING_SIZE 1024
#define MAX_CONCURRENT_DL_JOBS (DL_JOB_RING_SIZE - 1)
#define NUM_CONCURRENT_DL_SYMBOL_WINDOWS MAX_CONCURRENT_DL_JOBS
#define NUM_CONCURRENT_UL_SYMBOL_WINDOWS 128
#define NUM_EAXC_IDS (1 << 16)
_Static_assert(ORU_MAX_SRS_EAXC < ORU_EAXC_NONE, "an SRS antenna index fits oru_eaxc_map_t.index");
#define MAX_SECTIONS_PER_DL_STREAM 16 // C-Plane sections (e.g. split PRB ranges) sharing one (eaxc, beam) stream in a DL symbol
#define MAX_MBUFS_PER_SYMBOL 64
#define MAX_PRACH_JOBS 4 // PRACH C-Plane sections per slot and PRACH stream: one per start symbol (TDM occasion)
// Slots of PRACH jobs that the PRACH reader holds, as RU_RX_SLOT_DEPTH. The C-Plane for slot s + PRACH_SLOT_DEPTH
// releases the jobs of slot s, so it must arrive after the reader served slot s.
#define PRACH_SLOT_DEPTH 4
// The jobs the reader holds, and as many queued to it
#define PRACH_JOB_POOL_SIZE (2 * PRACH_SLOT_DEPTH * MAX_ANTENNAS * MAX_PRACH_JOBS)
_Static_assert(PRACH_JOB_POOL_SIZE < PRACH_JOB_RING_SIZE, "a ring holds the full PRACH job pool");
#define NUM_SECTION_IDS 4096 // 12-bit sectionId
#define SECTION_ID_UNCOUPLED 4095 // O-RAN CUS 7.5.3.1: sent when C-Plane and U-Plane aren't coupled via sectionId
#define ORU_BFW_NUM_BEAM_IDS (1 << 15)
#define ORU_BFW_NO_SLOT 0xFFFF
// Weight vectors held at once. Every beamId but 0 (CUS 7.5.3.9) can carry ext1/ext11 weights, so every one can hold
// current weights, and the other ORU_BFW_SLOTS - ORU_BFW_NUM_BEAM_IDS + 1 slots at least are free, so a superseded
// vector is rewritten only after that many more stores: about 10 slots of 24 layers with 2-PRB bundles.
#define ORU_BFW_SLOTS ORU_BFW_NO_SLOT
_Static_assert(ORU_BFW_SLOTS > ORU_BFW_NUM_BEAM_IDS, "every beamId needs a slot, and superseded weights a free one");
#define ORU_BFW_RING_SIZE (1 << 18) // bundle refs: a few slots of SE11 with one-PRB bundles on 4 eAxCs

// One weight vector. gen changes on every rewrite and is 0 while one is in progress.
typedef struct {
  _Atomic(uint32_t) gen;
  uint8_t n; // weights in w
  c16_t w[ORU_MAX_BF_WEIGHTS];
} oru_bfw_slot_t;

// One PRB bundle's beam: its beamId and the weights it had when the section arrived. gen 0: no dynamic weights.
typedef struct {
  uint16_t beam_id;
  uint16_t slot;
  uint32_t gen;
} oru_bfw_ref_t;

// One (eaxc, beam_id) pair's bookkeeping for a DL symbol: completion tracking and declared
// section_ids, no IQ. Payload fragments live in dl_symbol_job_t.fragments[] instead.
typedef struct {
  uint8_t eaxc_id;
  uint16_t beam_id;
  uint16_t section_ids[MAX_SECTIONS_PER_DL_STREAM]; // every C-Plane section_id declared into this stream
  oru_bfw_set_t section_bfw[MAX_SECTIONS_PER_DL_STREAM]; // dynamic weights of each of those sections
  int num_section_ids;
  int expected_iq; // PRBs declared via C-Plane for this stream, summed across its section_ids
  int received_iq; // PRBs actually received via U-Plane for this stream
} dl_stream_slot_t;

// One joined C-Plane+U-Plane PRB run. comp_method/iq_width come from the U-Plane packet itself,
// not the C-Plane declaration - sections in the same symbol aren't guaranteed the same compression.
typedef struct {
  uint8_t eaxc_id;
  uint16_t beam_id;
  int start_prbc;
  int num_prbc;
  fh_comp_method_t comp_method;
  uint8_t iq_width;
  oru_bfw_set_t bfw;
  void *iq_data; // points into mbuf; valid until this fragment is unpacked and mbuf is freed
  void *mbuf;
} dl_fragment_t;

typedef struct {
  dl_stream_slot_t streams[MAX_DL_STREAMS_PER_SYMBOL];
  int num_streams;
  dl_fragment_t fragments[MAX_DL_FRAGMENTS_PER_SYMBOL];
  int num_fragments;
  int num_fragment_prbs; // PRBs across fragments[], bounded by DL_IQ_ARENA_PRBS() for read_dl_iq_streams()
  uint64_t absolute_symbol;
  uint8_t section_id_seen[MAX_ANTENNAS][NUM_SECTION_IDS / 8]; // C-Plane sectionIds declared per eAxC: duplicate check
} dl_symbol_job_t;

typedef struct {
  uint64_t start_absolute_symbol;
  uint32_t num_symbols;
  int section_id;
  int num_prb;
  int start_prb;
  int filter_id;
  uint16_t beam_id; // section type 3 beamId: the PRACH beam for this stream (UL Rx beamforming)
  oru_bfw_set_t bfw; // dynamic weights of this section
  fh_comp_method_t comp_method;
  uint8_t iq_width;
  uint16_t eaxc; // eAxC ID of the corresponding C-Plane message (ecpriRtcid)
  int slot_in_frame;
  int aarx;
  bool served; // write_prach_iq() sent U-Plane for it
} prach_job_t;

// PRACH sections that the C-Plane thread queued for one slot and stream, for the duplicate, FDM and pool checks
typedef struct {
  int num;
  uint64_t start_symbol[MAX_PRACH_JOBS];
  int section_id[MAX_PRACH_JOBS];
} prach_cplane_entry_t;

// PRACH jobs of one slot and stream that the PRACH reader holds
typedef struct {
  int num;
  prach_job_t *jobs[MAX_PRACH_JOBS];
} prach_rx_entry_t;
typedef struct {
  _Atomic(uint64_t) dl_tdd_mismatch;
  _Atomic(uint64_t) ul_tdd_mismatch;
  _Atomic(uint64_t) ul_cplane_missing;
  _Atomic(uint64_t) prach_cplane_missing;
  _Atomic(uint64_t) prach_cplane_missing_ant;
  _Atomic(uint64_t) prach_cplane_missing_inactive;
  _Atomic(uint64_t) prach_cplane_missing_stale;
  _Atomic(uint64_t) prach_cplane_missing_early;
  _Atomic(uint64_t) prach_out_of_mbufs;
  _Atomic(uint64_t) prach_jobs_pool_exhausted;
  _Atomic(uint64_t) prach_sections_unserved;
  _Atomic(uint64_t) out_of_mbufs;
  _Atomic(uint64_t) total_uplane_sent;
  _Atomic(uint64_t) uplane_tx_dropped; // built, but not accepted by the transmit queue
  _Atomic(int64_t) ul_uplane_ota_delay_sum;
  _Atomic(uint64_t) ul_uplane_ota_delay_count;
  _Atomic(uint64_t) bfw_stale;
} thread_safe_stats_t;

typedef struct {
  dl_symbol_job_t dl_symbol_jobs[MAX_CONCURRENT_DL_JOBS];
  dl_symbol_job_t *dl_symbol_rx_window[NUM_CONCURRENT_DL_SYMBOL_WINDOWS];
  bool was_dl_symbol_completed[NUM_CONCURRENT_DL_SYMBOL_WINDOWS];
  // The C-Plane thread sends PRACH jobs to the PRACH reader (get_prach_bfw_set() and write_prach_iq(), one thread)
  // through prach_ready_jobs. The reader returns them through prach_free_jobs. Each table, indexed by
  // slot % PRACH_SLOT_DEPTH, has one user only.
  struct rte_ring *prach_free_jobs;
  struct rte_ring *prach_ready_jobs;
  prach_job_t prach_jobs_pool[PRACH_JOB_POOL_SIZE];
  prach_cplane_entry_t prach_cplane[PRACH_SLOT_DEPTH][MAX_ANTENNAS]; // C-Plane thread only
  prach_rx_entry_t prach_rx[PRACH_SLOT_DEPTH][MAX_ANTENNAS]; // PRACH reader only
  uint64_t current_absolute_symbol;
  uint64_t window_tail_symbol;
  uint64_t cplane_closed_tail_symbol;
  struct rte_ring *dl_free_jobs;
  struct rte_ring *dl_ready_jobs;
  struct rte_ring *ul_free_jobs;
  struct rte_ring *ul_ready_jobs;
  ul_job_t ul_jobs_pool[UL_JOB_RING_SIZE];
  uint32_t T2a_min_cp_sym_diff;
  uint32_t T2a_max_cp_sym_diff;
  uint32_t T2a_min_up_dl_sym_diff;
  uint32_t T2a_max_up_dl_sym_diff;
  struct xran_eaxcid_config eaxcid_config;
  oru_eaxc_map_t eaxc_map;
  int prach_kbar;
  int numerology;
  int num_prb;
  oru_packet_processor_stats_t stats;
  thread_safe_stats_t thread_safe_stats;
  uint8_t dl_symbol_bitmask[FH_SYMBOL_BITMASK_SIZE];
  uint8_t ul_symbol_bitmask[FH_SYMBOL_BITMASK_SIZE];
  uint16_t symbol_bitmask_length;
  alloc_func_t alloc_func;
  send_func_t send_func;
  void *io_controller;
  // O-RAN CUS 5.1.3.2.8: sequence IDs advance per UL eAxC. Assigned in send_uplane() under
  // ul_send_lock, in transmit order.
  uint8_t ul_seq_id[NUM_EAXC_IDS];
  rte_spinlock_t ul_send_lock;
  size_t mtu;
  fh_comp_method_t comp_method;
  int bfw_counts[ORU_MAX_BFW_COUNTS]; // weight counts per ext1/ext11 vector, tried in order
  int num_bfw_counts;
  // static compression: IQ widths of comp_method in both directions, 0 when dynamic
  uint8_t static_iq_width;
  uint8_t static_prach_iq_width;
  // ext11 decode output, sized at init for ORU_MAX_BF_WEIGHTS
  int ext11_max_bundles;
  uint16_t *ext11_beam_ids;
  c16_t *ext11_weights;
  // Dynamic beamforming weights (CUS 12.4.3), written only by handle_cplane_packet().
  // A beamId keeps its weights until new ones arrive for it. Superseded slots are
  // queued FIFO for reuse, so a section that cited them can still read them.
  // get_bf_weights() detects the reuse through the slot gen.
  oru_bfw_slot_t *bfw_slots;
  uint16_t *bfw_beam_slot;
  uint16_t *bfw_free; // FIFO of ORU_BFW_SLOTS
  uint32_t bfw_free_head;
  uint32_t bfw_free_count;
  uint32_t bfw_gen;
  oru_bfw_ref_t *bfw_ring;
  _Atomic(uint32_t) bfw_ring_reserve;
} oru_packet_processor_context_t;

// U-Plane packets carry (eaxc, section_id) - find which beam-stream declared that section_id.
static dl_stream_slot_t *find_dl_stream_by_section(dl_symbol_job_t *job, uint8_t eaxc_id, uint16_t section_id, oru_bfw_set_t *bfw)
{
  for (int s = 0; s < job->num_streams; s++) {
    dl_stream_slot_t *stream = &job->streams[s];
    if (stream->eaxc_id != eaxc_id) {
      continue;
    }
    for (int i = 0; i < stream->num_section_ids; i++) {
      if (stream->section_ids[i] == section_id) {
        if (bfw)
          *bfw = stream->section_bfw[i];
        return stream;
      }
    }
  }
  return NULL;
}

// Only C-Plane creates stream slots; a U-Plane packet with no match counts as
// uplane_missing_cplane rather than fabricating a zero-expected_iq slot.
static dl_stream_slot_t *find_or_add_dl_stream(dl_symbol_job_t *job, uint8_t eaxc_id, uint16_t beam_id)
{
  for (int s = 0; s < job->num_streams; s++) {
    if (job->streams[s].eaxc_id == eaxc_id && job->streams[s].beam_id == beam_id) {
      return &job->streams[s];
    }
  }
  if (job->num_streams >= MAX_DL_STREAMS_PER_SYMBOL) {
    return NULL;
  }
  dl_stream_slot_t *slot = &job->streams[job->num_streams++];
  memset(slot, 0, sizeof(*slot));
  slot->eaxc_id = eaxc_id;
  slot->beam_id = beam_id;
  return slot;
}

// Appends one joined PRB run; mbuf ownership passes to the job, freed later by read_dl_iq_streams().
// Refuses it when the symbol's fragments would no longer fit read_dl_iq_streams()'s packed arena.
static dl_fragment_t *add_dl_fragment(dl_symbol_job_t *job,
                                      uint8_t eaxc_id,
                                      uint16_t beam_id,
                                      const oru_bfw_set_t *bfw,
                                      int num_prb,
                                      int max_prbs)
{
  if (job->num_fragments >= MAX_DL_FRAGMENTS_PER_SYMBOL || job->num_fragment_prbs + num_prb > max_prbs) {
    return NULL;
  }
  dl_fragment_t *frag = &job->fragments[job->num_fragments++];
  job->num_fragment_prbs += num_prb;
  frag->eaxc_id = eaxc_id;
  frag->beam_id = beam_id;
  frag->bfw = *bfw;
  return frag;
}

// Forgets the weights of every beamId. get_bf_weights() then reads earlier sets as stale.
static void reset_bf_weights(oru_packet_processor_context_t *ctx)
{
  for (int b = 0; b < ORU_BFW_NUM_BEAM_IDS; b++)
    ctx->bfw_beam_slot[b] = ORU_BFW_NO_SLOT;
  for (int i = 0; i < ORU_BFW_SLOTS; i++) {
    atomic_store_explicit(&ctx->bfw_slots[i].gen, 0, memory_order_relaxed);
    ctx->bfw_free[i] = i;
  }
  ctx->bfw_free_head = 0;
  ctx->bfw_free_count = ORU_BFW_SLOTS;
}

void *init_packet_processor(int numerology,
                            int num_prb,
                            uint32_t T2a_cp_min_uS,
                            uint32_t T2a_cp_max_uS,
                            uint32_t T2a_up_min_uS,
                            uint32_t T2a_up_max_uS,
                            int num_dl_slots,
                            int num_ul_slots,
                            int num_dl_symbols,
                            int num_ul_symbols,
                            int tdd_pattern_length_slots,
                            alloc_func_t alloc_func,
                            send_func_t send_func,
                            void *io_controller,
                            size_t mtu,
                            const oru_eaxc_lists_t *eaxc_lists,
                            fh_comp_method_t comp_method,
                            int prach_kbar)
{
  oru_packet_processor_context_t *ctx = calloc(1, sizeof(*ctx));
  ctx->alloc_func = alloc_func;
  ctx->send_func = send_func;
  rte_spinlock_init(&ctx->ul_send_lock);
  ctx->io_controller = io_controller;
  ctx->current_absolute_symbol = 0;
  ctx->num_prb = num_prb;
  ctx->numerology = numerology;
  ctx->mtu = mtu;
  oru_eaxc_map_init(&ctx->eaxc_map, eaxc_lists);
  AssertFatal(prach_kbar >= 0 && prach_kbar + FH_PRACH_NUM_SUBCARRIERS * 2 <= FH_PRACH_NUM_PRBS * FH_VALS_PER_PRB,
              "PRACH kbar %d out of range\n",
              prach_kbar);
  ctx->prach_kbar = prach_kbar;
  ctx->comp_method = comp_method;
  // A section has at most num_prb PRBs (Type 3 PRBs are at the carrier SCS), and bundleOffset (6 bits) adds at most 63
  // bundles
  ctx->ext11_max_bundles = num_prb + 63;
  ctx->ext11_beam_ids = malloc(ctx->ext11_max_bundles * sizeof(*ctx->ext11_beam_ids));
  ctx->ext11_weights = malloc((size_t)ctx->ext11_max_bundles * ORU_MAX_BF_WEIGHTS * sizeof(*ctx->ext11_weights));
  AssertFatal(ctx->ext11_beam_ids != NULL && ctx->ext11_weights != NULL, "ext11 buffer allocation failed\n");
  ctx->bfw_slots = calloc(ORU_BFW_SLOTS, sizeof(*ctx->bfw_slots));
  ctx->bfw_beam_slot = malloc(ORU_BFW_NUM_BEAM_IDS * sizeof(*ctx->bfw_beam_slot));
  ctx->bfw_free = malloc(ORU_BFW_SLOTS * sizeof(*ctx->bfw_free));
  ctx->bfw_ring = malloc(ORU_BFW_RING_SIZE * sizeof(*ctx->bfw_ring));
  AssertFatal(ctx->bfw_slots != NULL && ctx->bfw_beam_slot != NULL && ctx->bfw_free != NULL && ctx->bfw_ring != NULL,
              "beamforming weight buffer allocation failed\n");
  reset_bf_weights(ctx);
  ctx->T2a_min_cp_sym_diff = fh_us_to_symbols(numerology, T2a_cp_min_uS);
  ctx->T2a_max_cp_sym_diff = fh_us_to_symbols(numerology, T2a_cp_max_uS);
  ctx->T2a_min_up_dl_sym_diff = fh_us_to_symbols(numerology, T2a_up_min_uS);
  ctx->T2a_max_up_dl_sym_diff = fh_us_to_symbols(numerology, T2a_up_max_uS);
  ctx->dl_ready_jobs = rte_ring_create("dl_ready_jobs", DL_JOB_RING_SIZE, rte_socket_id(), 0);
  AssertFatal(ctx->dl_ready_jobs != NULL, "Failed to create ring dl_ready_jobs\n");
  ctx->dl_free_jobs = rte_ring_create("dl_free_jobs", DL_JOB_RING_SIZE, rte_socket_id(), 0);
  AssertFatal(ctx->dl_free_jobs != NULL, "Failed to create ring dl_free_jobs\n");
  for (int i = 0; i < MAX_CONCURRENT_DL_JOBS; i++) {
    rte_ring_enqueue(ctx->dl_free_jobs, (void *)&ctx->dl_symbol_jobs[i]);
  }
  ctx->ul_ready_jobs = rte_ring_create("ul_ready_jobs", UL_JOB_RING_SIZE, rte_socket_id(), 0);
  AssertFatal(ctx->ul_ready_jobs != NULL, "Failed to create ring ul_ready_jobs\n");
  ctx->ul_free_jobs = rte_ring_create("ul_free_jobs", UL_JOB_RING_SIZE, rte_socket_id(), 0);
  AssertFatal(ctx->ul_free_jobs != NULL, "Failed to create ring ul_free_jobs\n");
  for (int i = 0; i < UL_JOB_RING_SIZE - 1; i++) {
    rte_ring_enqueue(ctx->ul_free_jobs, (void *)&ctx->ul_jobs_pool[i]);
  }
  ctx->prach_ready_jobs = rte_ring_create("prach_ready_jobs", PRACH_JOB_RING_SIZE, rte_socket_id(), 0);
  AssertFatal(ctx->prach_ready_jobs != NULL, "Failed to create ring prach_ready_jobs\n");
  ctx->prach_free_jobs = rte_ring_create("prach_free_jobs", PRACH_JOB_RING_SIZE, rte_socket_id(), 0);
  AssertFatal(ctx->prach_free_jobs != NULL, "Failed to create ring prach_free_jobs\n");
  for (int i = 0; i < PRACH_JOB_POOL_SIZE; i++) {
    rte_ring_enqueue(ctx->prach_free_jobs, (void *)&ctx->prach_jobs_pool[i]);
  }

  ctx->eaxcid_config = (struct xran_eaxcid_config){.mask_cuPortId = 0xF000,
                                                   .mask_bandSectorId = 0x0F00,
                                                   .mask_ccId = 0x00F0,
                                                   .mask_ruPortId = 0x000F,
                                                   .bit_cuPortId = 12,
                                                   .bit_bandSectorId = 8,
                                                   .bit_ccId = 4,
                                                   .bit_ruPortId = 0};

  ctx->symbol_bitmask_length = tdd_pattern_length_slots * NR_SYMBOLS_PER_SLOT;
  for (int i = 0; i < num_dl_slots * NR_SYMBOLS_PER_SLOT + num_dl_symbols; i++) {
    fh_bitmap_set(ctx->dl_symbol_bitmask, i);
  }
  int last_bit = ctx->symbol_bitmask_length - 1;
  for (int i = 0; i < num_ul_slots * NR_SYMBOLS_PER_SLOT + num_ul_symbols; i++) {
    fh_bitmap_set(ctx->ul_symbol_bitmask, last_bit - i);
  }
  return ctx;
}

// Call before C-Plane traffic starts: new counts drop the stored weights, and the C-Plane thread writes them without a lock.
void set_bf_weight_counts(void *context, const int *counts, int num_counts)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  AssertFatal(num_counts >= 0 && num_counts <= ORU_MAX_BFW_COUNTS,
              "%d weight counts, at most %d supported\n",
              num_counts,
              ORU_MAX_BFW_COUNTS);
  for (int i = 0; i < num_counts; i++) {
    AssertFatal(counts[i] > 0 && counts[i] <= ORU_MAX_BF_WEIGHTS,
                "weight count %d out of range [1..%d]\n",
                counts[i],
                ORU_MAX_BF_WEIGHTS);
    for (int j = 0; j < i; j++)
      AssertFatal(abs(counts[i] - counts[j]) >= 4,
                  "weight counts %d and %d must differ by 4 or more to tell their vectors apart\n",
                  counts[j],
                  counts[i]);
  }
  if (num_counts != ctx->num_bfw_counts || memcmp(counts, ctx->bfw_counts, num_counts * sizeof(*counts)) != 0)
    reset_bf_weights(ctx);
  memcpy(ctx->bfw_counts, counts, num_counts * sizeof(*counts));
  ctx->num_bfw_counts = num_counts;
}

void set_num_bf_weights(void *context, int num_bf_weights)
{
  AssertFatal(num_bf_weights >= 0, "num_bf_weights %d is negative\n", num_bf_weights);
  set_bf_weight_counts(context, &num_bf_weights, num_bf_weights > 0);
}

oru_eaxc_lists_t oru_eaxc_ru_port_lists(int prach_eaxc_offset)
{
  AssertFatal(prach_eaxc_offset >= 0 && prach_eaxc_offset < NUM_RU_PORT_IDS,
              "prach_eaxc_offset %d out of range [0..%d]\n",
              prach_eaxc_offset,
              NUM_RU_PORT_IDS - 1);
  oru_eaxc_lists_t lists = {.key_mask = NUM_RU_PORT_IDS - 1,
                            .num = {NUM_RU_PORT_IDS, NUM_RU_PORT_IDS, NUM_RU_PORT_IDS - prach_eaxc_offset, 0}};
  for (int i = 0; i < NUM_RU_PORT_IDS; i++) {
    lists.id[ORU_EAXC_DL][i] = i;
    lists.id[ORU_EAXC_UL][i] = i;
  }
  for (int i = 0; i < lists.num[ORU_EAXC_PRACH]; i++)
    lists.id[ORU_EAXC_PRACH][i] = prach_eaxc_offset + i;
  return lists;
}

void oru_eaxc_map_init(oru_eaxc_map_t *map, const oru_eaxc_lists_t *lists)
{
  memset(map->index, ORU_EAXC_NONE, sizeof(map->index));
  map->key_mask = lists->key_mask;
  for (int k = 0; k < ORU_EAXC_NUM_KINDS; k++) {
    for (int i = 0; i < lists->num[k]; i++) {
      const uint16_t key = lists->id[k][i] & map->key_mask;
      AssertFatal(map->index[k][key] == ORU_EAXC_NONE, "eAxC ID 0x%04x is twice in eAxC list %d\n", key, k);
      map->index[k][key] = i;
    }
  }
  // SRS and PUSCH are both UL Section Type 1: only the eAxC ID tells them apart
  for (int i = 0; i < lists->num[ORU_EAXC_SRS]; i++) {
    const uint16_t key = lists->id[ORU_EAXC_SRS][i] & map->key_mask;
    AssertFatal(map->index[ORU_EAXC_UL][key] == ORU_EAXC_NONE, "eAxC ID 0x%04x is in the UL and the SRS eAxC lists\n", key);
  }
}

oru_flow_t oru_eaxc_classify(const oru_eaxc_map_t *map, bool prach, bool dl, uint16_t eaxc)
{
  oru_eaxc_kind_t kind = prach ? ORU_EAXC_PRACH : dl ? ORU_EAXC_DL : ORU_EAXC_UL;
  if (kind == ORU_EAXC_UL && oru_eaxc_index(map, ORU_EAXC_SRS, eaxc) >= 0)
    kind = ORU_EAXC_SRS;
  return (oru_flow_t){.eaxc = eaxc, .kind = kind, .index = oru_eaxc_index(map, kind, eaxc)};
}

void set_static_compression(void *context, int iq_width, int prach_iq_width)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  if (iq_width == 0)
    return;
  if (prach_iq_width == 0)
    prach_iq_width = iq_width;
  AssertFatal(ctx->comp_method != FH_COMP_NONE, "static compression needs a compression method (comp_method)\n");
  AssertFatal(iq_width >= 1 && iq_width <= XRAN_IQ_BITS_UNCOMPRESSED, "static iq_width %d out of range [1..16]\n", iq_width);
  AssertFatal(prach_iq_width >= 1 && prach_iq_width <= XRAN_IQ_BITS_UNCOMPRESSED,
              "static PRACH iq_width %d out of range [1..16]\n",
              prach_iq_width);
  ctx->static_iq_width = iq_width;
  ctx->static_prach_iq_width = prach_iq_width;
  LOG_I(HW, "O-RU: static compression, iq_width %d, PRACH iq_width %d\n", iq_width, prach_iq_width);
}

// The UL compression of a C-Plane message with udCompHdr ud: the static one if set, else the one ud gives
static fh_comp_t ul_compression(const oru_packet_processor_context_t *ctx, const struct xran_radioapp_udComp_header *ud, bool prach)
{
  if (ctx->static_iq_width)
    return (fh_comp_t){.method = ctx->comp_method, .iq_width = prach ? ctx->static_prach_iq_width : ctx->static_iq_width};
  return (fh_comp_t){.method = ud->udCompMeth, .iq_width = ud->udIqWidth == 0 ? XRAN_IQ_BITS_UNCOMPRESSED : ud->udIqWidth};
}

// Length of the udCompHdr of a UL U-Plane section: 0 when it is uncompressed or the compression is static
static size_t ul_comp_hdr_len(const oru_packet_processor_context_t *ctx, fh_comp_method_t method)
{
  return method != FH_COMP_NONE && !ctx->static_iq_width ? sizeof(struct data_section_compression_hdr) : 0;
}

// Writes the udCompHdr of a UL U-Plane section at p if the section carries one; returns the start of its IQ data
static uint8_t *put_ul_comp_hdr(const oru_packet_processor_context_t *ctx, uint8_t *p, fh_comp_method_t method, int iq_width)
{
  if (!ul_comp_hdr_len(ctx, method))
    return p;
  struct data_section_compression_hdr *hdr = (struct data_section_compression_hdr *)p;
  hdr->ud_comp_hdr.ud_comp_meth = method;
  hdr->ud_comp_hdr.ud_iq_width = XRAN_CONVERT_IQWIDTH(iq_width);
  hdr->rsrvd = 0;
  return (uint8_t *)(hdr + 1);
}

void cleanup_packet_processor(void *context)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  if (ctx) {
    print_packet_processor_stats(ctx);
    if (ctx->dl_ready_jobs) {
      rte_ring_free(ctx->dl_ready_jobs);
    }
    if (ctx->dl_free_jobs) {
      rte_ring_free(ctx->dl_free_jobs);
    }
    if (ctx->ul_ready_jobs) {
      rte_ring_free(ctx->ul_ready_jobs);
    }
    if (ctx->ul_free_jobs) {
      rte_ring_free(ctx->ul_free_jobs);
    }
    if (ctx->prach_ready_jobs) {
      rte_ring_free(ctx->prach_ready_jobs);
    }
    if (ctx->prach_free_jobs) {
      rte_ring_free(ctx->prach_free_jobs);
    }
    free(ctx->ext11_beam_ids);
    free(ctx->ext11_weights);
    free(ctx->bfw_slots);
    free(ctx->bfw_beam_slot);
    free(ctx->bfw_free);
    free(ctx->bfw_ring);
    free(ctx);
  }
}

static bool dl_job_fully_delivered(const dl_symbol_job_t *job)
{
  for (int s = 0; s < job->num_streams; s++) {
    if (job->streams[s].received_iq != job->streams[s].expected_iq) {
      return false;
    }
  }
  return true;
}

// Releases a job early once its C-Plane window has closed and everything declared has already
// arrived, instead of waiting for push_symbol_job()'s mandatory backstop.
static void release_cplane_complete_jobs(oru_packet_processor_context_t *ctx, uint64_t absolute_symbol)
{
  while (ctx->cplane_closed_tail_symbol <= absolute_symbol) {
    if (!fh_bitmap_test(ctx->dl_symbol_bitmask, ctx->cplane_closed_tail_symbol % ctx->symbol_bitmask_length)) {
      ctx->cplane_closed_tail_symbol++;
      continue;
    }
    uint32_t job_index = ctx->cplane_closed_tail_symbol % NUM_CONCURRENT_DL_SYMBOL_WINDOWS;
    dl_symbol_job_t *job = ctx->dl_symbol_rx_window[job_index];
    if (job && job->absolute_symbol == ctx->cplane_closed_tail_symbol && dl_job_fully_delivered(job)) {
      ctx->dl_symbol_rx_window[job_index] = NULL;
      ctx->was_dl_symbol_completed[job_index] = true;
      int ret = rte_ring_enqueue(ctx->dl_ready_jobs, (void *)job);
      if (ret != 0) {
        ctx->stats.application_too_slow++;
      }
    }
    ctx->cplane_closed_tail_symbol++;
  }
}

// Mandatory backstop, run on timer expiry: force-flushes every DL symbol job by its T2a deadline,
// complete or not. Symbols already released early by release_cplane_complete_jobs() are skipped
// via was_dl_symbol_completed.
void push_symbol_job(oru_packet_processor_context_t *ctx, uint64_t absolute_symbol)
{
  while (ctx->window_tail_symbol <= absolute_symbol) {
    if (!fh_bitmap_test(ctx->dl_symbol_bitmask, ctx->window_tail_symbol % ctx->symbol_bitmask_length)) {
      // skip non-dl symbols
      ctx->window_tail_symbol++;
      continue;
    }

    uint32_t job_index = ctx->window_tail_symbol % NUM_CONCURRENT_DL_SYMBOL_WINDOWS;
    dl_symbol_job_t *job = ctx->dl_symbol_rx_window[job_index];
    if (job) {
      // Still sitting in the window (incomplete or never checked) - force flush whatever is there.
      ctx->dl_symbol_rx_window[job_index] = NULL;
      ctx->was_dl_symbol_completed[job_index] = false;
      int ret = rte_ring_enqueue(ctx->dl_ready_jobs, (void *)job);
      if (ret != 0) {
        ctx->stats.application_too_slow++;
      }
    } else if (ctx->was_dl_symbol_completed[job_index]) {
      // Already released early for this exact symbol by release_cplane_complete_jobs() - nothing to do.
      ctx->was_dl_symbol_completed[job_index] = false;
    } else {
      // Never got a single C-plane packet for this symbol - push an empty placeholder so the
      // consumer still sees every DL symbol.
      int ret = rte_ring_dequeue(ctx->dl_free_jobs, (void **)&job);
      if (ret != 0) {
        ctx->stats.application_too_slow++;
        return;
      }
      memset(job, 0, sizeof(*job));
      job->absolute_symbol = ctx->window_tail_symbol;
      ret = rte_ring_enqueue(ctx->dl_ready_jobs, (void *)job);
      if (ret != 0) {
        ctx->stats.application_too_slow++;
      }
    }
    ctx->window_tail_symbol++;
  }
}

void handle_absolute_symbol_tick(void *context, uint64_t absolute_symbol)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  if (ctx->current_absolute_symbol == 0) {
    ctx->current_absolute_symbol = absolute_symbol - 1;
    ctx->window_tail_symbol = absolute_symbol - 1;
    ctx->cplane_closed_tail_symbol = absolute_symbol - 1;
  }
  ctx->current_absolute_symbol = absolute_symbol;
  // Guard against underflow: T2a_min_*_sym_diff can legitimately be 0.
  if (ctx->T2a_min_cp_sym_diff > 0) {
    uint64_t cplane_closed_symbol = ctx->current_absolute_symbol + ctx->T2a_min_cp_sym_diff - 1;
    release_cplane_complete_jobs(ctx, cplane_closed_symbol);
  }
  uint32_t min_t2a_min_sym_diff =
      ctx->T2a_min_cp_sym_diff < ctx->T2a_min_up_dl_sym_diff ? ctx->T2a_min_cp_sym_diff : ctx->T2a_min_up_dl_sym_diff;
  uint64_t window_expiry_symbol = ctx->current_absolute_symbol + (min_t2a_min_sym_diff > 0 ? min_t2a_min_sym_diff - 1 : 0);
  push_symbol_job(ctx, window_expiry_symbol);
}

void get_dl_symbol_bitmask(void *context, const uint8_t **bitmask, uint16_t *bit_length)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  *bitmask = ctx->dl_symbol_bitmask;
  *bit_length = ctx->symbol_bitmask_length;
}

void handle_uplane_packet(void *context, void *pkt)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  ctx->stats.total_uplane_received++;
  const uint16_t eaxc = rte_be_to_cpu_16(rte_pktmbuf_mtod((struct rte_mbuf *)pkt, struct xran_ecpri_hdr *)->ecpri_xtc_id);
  void *iq_data_start = NULL;
  uint8_t CC_ID = 0xFF;
  uint8_t Ant_ID = 0xFF;
  uint8_t frame_id;
  uint8_t subframe_id;
  uint8_t slot_id;
  uint8_t symb_id;
  uint8_t filter_id;
  union ecpri_seq_id seq_id;
  uint16_t num_prbu;
  uint16_t start_prbu;
  uint16_t sym_inc;
  uint16_t rb;
  uint16_t sect_id;
  // Static compression is an M-Plane setting: the U-Plane sections carry no udCompHdr
  const bool static_comp = ctx->static_iq_width != 0;
  const bool has_comp_hdr = !static_comp && ctx->comp_method != FH_COMP_NONE;
  uint8_t compMeth = static_comp ? ctx->comp_method : 0;
  uint8_t iqWidth = ctx->static_iq_width;
  int ret = xran_extract_iq_samples(pkt,
                                    &ctx->eaxcid_config,
                                    &iq_data_start,
                                    &CC_ID,
                                    &Ant_ID,
                                    &frame_id,
                                    &subframe_id,
                                    &slot_id,
                                    &symb_id,
                                    &filter_id,
                                    &seq_id,
                                    &num_prbu,
                                    &start_prbu,
                                    &sym_inc,
                                    &rb,
                                    &sect_id,
                                    has_comp_hdr,
                                    static_comp,
                                    &compMeth,
                                    &iqWidth);
  if (ret == 0) {
    LOG_W(HW, "Error reading packet\n");
    rte_pktmbuf_free(pkt);
    return;
  }
  if (has_comp_hdr && compMeth >= FH_COMP_NUM_METHODS) {
    LOG_W(HW, "U-plane packet: invalid compression method %u, dropping\n", compMeth);
    rte_pktmbuf_free(pkt);
    return;
  }
  // The DL stream of the eAxC replaces its RU port
  const int dl_stream = oru_eaxc_index(&ctx->eaxc_map, ORU_EAXC_DL, eaxc);
  if (dl_stream < 0) {
    // Wire-controlled field - drop rather than let a malformed/out-of-range packet crash the process.
    ctx->stats.invalid_eaxc_id++;
    rte_pktmbuf_free(pkt);
    return;
  }
  Ant_ID = dl_stream;
  uint16_t effective_num_prbu = num_prbu == 0 ? ctx->num_prb : num_prbu;
  uint8_t effective_iq_width = iqWidth == 0 ? XRAN_IQ_BITS_UNCOMPRESSED : iqWidth;
  // start_prbu/num_prbu are wire-controlled. combine_dl_streams() writes num_prb PRBs at start_prb
  // into a txDataF buffer sized for ctx->num_prb PRBs - reject anything that wouldn't fit.
  if (start_prbu > ctx->num_prb || effective_num_prbu > (uint16_t)(ctx->num_prb - start_prbu)) {
    LOG_W(HW,
          "U-plane packet: start_prbu %u + num_prbu %u exceeds configured num_prb %d, dropping\n",
          start_prbu,
          effective_num_prbu,
          ctx->num_prb);
    ctx->stats.uplane_err_prb_range++;
    rte_pktmbuf_free(pkt);
    return;
  }
  // ret is the packet length still remaining after xran_extract_iq_samples() stripped the headers -
  // verify it actually holds the IQ payload the header claims, before iq_data_start is handed off
  // to the deferred unpack_iq() in read_dl_iq_streams().
  size_t expected_bytes = compMeth != FH_COMP_NONE ? (size_t)effective_num_prbu * FH_COMP_PRB_BYTES(effective_iq_width)
                                                   : (size_t)effective_num_prbu * NR_NB_SC_PER_RB * 2 * sizeof(uint16_t);
  if ((size_t)ret < expected_bytes) {
    LOG_W(HW,
          "U-plane packet: payload too short (%d bytes, need %zu for %u PRBs), dropping\n",
          ret,
          expected_bytes,
          effective_num_prbu);
    ctx->stats.uplane_err_short_payload++;
    rte_pktmbuf_free(pkt);
    return;
  }
  LOG_D(HW,
        "ORAN: U-plane packet received. CC_ID %d, Ant_ID %d, frame_id %d, subframe_id %d, slot_id %d, symb_id %d, filter_id %d, "
        "num_prbu %d, start_prbu %d, sym_inc %d, rb %d, sect_id %d, compMeth %d, iqWidth %d\n",
        CC_ID,
        Ant_ID,
        frame_id,
        subframe_id,
        slot_id,
        symb_id,
        filter_id,
        num_prbu,
        start_prbu,
        sym_inc,
        rb,
        sect_id,
        compMeth,
        iqWidth);

  int32_t diff = fh_header_symbol_diff(ctx->numerology, ctx->current_absolute_symbol, frame_id, subframe_id, slot_id, symb_id);
  fh_histogram_count(&ctx->stats.dl_uplane_hist, diff);
  if (diff > (int32_t)ctx->T2a_max_up_dl_sym_diff) {
    ctx->stats.uplane_err_early++;
    rte_pktmbuf_free(pkt);
    return;
  }
  if (diff < (int32_t)ctx->T2a_min_up_dl_sym_diff) {
    ctx->stats.uplane_err_late++;
    rte_pktmbuf_free(pkt);
    return;
  }
  uint64_t target_absolute_symbol = ctx->current_absolute_symbol + diff;
  bool is_dl_symbol = fh_bitmap_test(ctx->dl_symbol_bitmask, target_absolute_symbol % ctx->symbol_bitmask_length);
  if (!is_dl_symbol) {
    ctx->stats.dl_tdd_mismatch++;
    rte_pktmbuf_free(pkt);
    return;
  }
  uint32_t job_index = target_absolute_symbol % NUM_CONCURRENT_DL_SYMBOL_WINDOWS;
  dl_symbol_job_t *job = ctx->dl_symbol_rx_window[job_index];
  if (!job) {
    ctx->stats.uplane_err_late++;
    rte_pktmbuf_free(pkt);
    return;
  }

  if (job->absolute_symbol != target_absolute_symbol) {
    ctx->stats.uplane_err_late++;
    rte_pktmbuf_free(pkt);
    return;
  }

  oru_bfw_set_t bfw;
  dl_stream_slot_t *stream = find_dl_stream_by_section(job, Ant_ID, sect_id, &bfw);
  if (!stream) {
    // C-Plane never declared this (eaxc, section) - drop rather than guess.
    ctx->stats.uplane_missing_cplane++;
    rte_pktmbuf_free(pkt);
    return;
  }

  dl_fragment_t *frag = add_dl_fragment(job, Ant_ID, stream->beam_id, &bfw, effective_num_prbu, DL_IQ_ARENA_PRBS(ctx->num_prb));
  if (!frag) {
    ctx->stats.dl_fragments_pool_exhausted++;
    LOG_W(HW, "ORU: Dropping extra segment for Ant %d, sym %lu\n", Ant_ID, target_absolute_symbol);
    rte_pktmbuf_free(pkt);
    return;
  }
  frag->start_prbc = start_prbu;
  frag->num_prbc = effective_num_prbu;
  frag->iq_data = iq_data_start;
  frag->mbuf = pkt;
  frag->comp_method = (fh_comp_method_t)compMeth;
  frag->iq_width = effective_iq_width;
  // Only counted once actually stored - crediting a dropped fragment would let
  // dl_job_fully_delivered() falsely report this symbol complete.
  stream->received_iq += frag->num_prbc;
  // Release happens in release_cplane_complete_jobs() or push_symbol_job(), not here.
  return;
}

// Symbols from now to the frame, slot and startSymbolId of a C-Plane message, with the 8-bit frameId wrap
static int32_t cplane_symbol_diff(const oru_packet_processor_context_t *ctx, const struct xran_cp_radioapp_common_header *cmnhdr)
{
  return fh_header_symbol_diff(ctx->numerology,
                               ctx->current_absolute_symbol,
                               cmnhdr->field.frameId,
                               cmnhdr->field.subframeId,
                               cmnhdr->field.slotId,
                               cmnhdr->field.startSymbolId);
}

// Errors of one Section Type 1 or Type 3 section. The message handler counts each one once per message, like the
// message checks.
enum {
  SECTION_ERR_EARLY = 1 << 0,
  SECTION_ERR_LATE = 1 << 1,
  SECTION_ERR_DUP = 1 << 2,
  SECTION_ERR_TOO_SLOW = 1 << 3,
  SECTION_ERR_STREAM_POOL = 1 << 4,
  SECTION_ERR_STREAM_SECTIONS = 1 << 5,
  SECTION_ERR_NUM_SYMBOLS = 1 << 6,
  SECTION_ERR_PRACH_FDM = 1 << 7,
  SECTION_ERR_PRACH_POOL = 1 << 8,
  SECTION_ERR_TDD = 1 << 9,
};

// Registers one DL section of eAxC ant_id whose message starts diff symbols from now; the message's first symbol has
// already passed the timing and TDD checks. Returns the SECTION_ERR_* flags of the section.
static unsigned handle_dl_cplane_section(oru_packet_processor_context_t *ctx,
                                         struct xran_cp_radioapp_section1 *section,
                                         int ant_id,
                                         int32_t diff,
                                         const oru_bfw_set_t *bfw)
{
  uint64_t target_absolute_symbol = ctx->current_absolute_symbol + diff;
  int num_symbols = section->hdr.u.s1.numSymbol;
  // Symbol i of the section is diff + i symbols from now. The first symbol passed the window, so only the last one can
  // be early: check it before registering any symbol.
  if (diff + num_symbols - 1 > (int32_t)ctx->T2a_max_cp_sym_diff)
    return SECTION_ERR_EARLY;
  for (int i = 0; i < num_symbols; i++) {
    uint32_t job_index = (target_absolute_symbol + i) % NUM_CONCURRENT_DL_SYMBOL_WINDOWS;
    dl_symbol_job_t *job = ctx->dl_symbol_rx_window[job_index];
    if (!job) {
      // First C-Plane packet for this symbol.
      int ret = rte_ring_dequeue(ctx->dl_free_jobs, (void **)&job);
      if (ret != 0)
        return SECTION_ERR_TOO_SLOW;
      job->absolute_symbol = target_absolute_symbol + i;
      job->num_streams = 0;
      job->num_fragments = 0;
      job->num_fragment_prbs = 0;
      memset(job->section_id_seen, 0, sizeof(job->section_id_seen));
      ctx->dl_symbol_rx_window[job_index] = job;
      ctx->was_dl_symbol_completed[job_index] = false;
    } else {
      if (job->absolute_symbol != target_absolute_symbol + i)
        return SECTION_ERR_LATE;
    }
    uint16_t section_id = section->hdr.u1.common.sectionId;
    if (fh_bitmap_test(job->section_id_seen[ant_id], section_id)) {
      // Duplicate C-Plane packet for this section_id.
      return SECTION_ERR_DUP;
    }
    dl_stream_slot_t *stream = find_or_add_dl_stream(job, (uint8_t)ant_id, section->hdr.u.s1.beamId);
    if (!stream)
      return SECTION_ERR_STREAM_POOL;
    if (stream->num_section_ids >= MAX_SECTIONS_PER_DL_STREAM)
      return SECTION_ERR_STREAM_SECTIONS;
    stream->section_bfw[stream->num_section_ids] = *bfw;
    stream->section_ids[stream->num_section_ids++] = section_id;
    fh_bitmap_set(job->section_id_seen[ant_id], section_id);
    stream->expected_iq += section->hdr.u1.common.numPrbc == 0 ? ctx->num_prb : section->hdr.u1.common.numPrbc;
    // comp_method/iq_width come from each U-Plane packet's own header, not the C-Plane
    // declaration - see dl_fragment_t.
  }
  return 0;
}

// Queues one UL section of flow (UL or SRS) as a UL job starting at target_absolute_symbol; the message has already
// passed the timing and TDD checks. Returns the SECTION_ERR_* flags of the section.
static unsigned handle_ul_cplane_section(oru_packet_processor_context_t *ctx,
                                         const struct xran_cp_radioapp_section1_header *hdr,
                                         struct xran_cp_radioapp_section1 *section,
                                         oru_flow_t flow,
                                         uint64_t target_absolute_symbol,
                                         const oru_bfw_set_t *bfw,
                                         oru_pcap_cplane_snap_t *snap)
{
  int num_symbols = section->hdr.u.s1.numSymbol;
  if (num_symbols <= 0)
    return SECTION_ERR_NUM_SYMBOLS;
  ul_job_t *ul_job = NULL;
  if (rte_ring_dequeue(ctx->ul_free_jobs, (void **)&ul_job) == 0) {
    memset(ul_job, 0, sizeof(*ul_job));
    ul_job->response_payload.section_id = section->hdr.u1.common.sectionId;
    const fh_comp_t comp = ul_compression(ctx, &hdr->udComp, false);
    ul_job->response_payload.comp_method = comp.method;
    ul_job->response_payload.iq_width = comp.iq_width;
    fh_split_absolute_symbol(ctx->numerology, target_absolute_symbol, &ul_job->hyper_frame, &ul_job->frame, &ul_job->slot_in_frame, &ul_job->symbol);
    ul_job->num_symbols = num_symbols;
    ul_job->antenna_id = flow.index;
    ul_job->eaxc = flow.eaxc;
    ul_job->srs = flow.kind == ORU_EAXC_SRS;
    ul_job->beam_id = section->hdr.u.s1.beamId;
    ul_job->num_prb = section->hdr.u1.common.numPrbc == 0 ? ctx->num_prb : section->hdr.u1.common.numPrbc;
    ul_job->start_prb = section->hdr.u1.common.startPrbc;
    ul_job->bfw = *bfw;
    int ret = rte_ring_enqueue(ctx->ul_ready_jobs, (void *)ul_job);
    AssertFatal(ret == 0, "Failed to enqueue ul_job to ul_ready_jobs ring\n");
    oru_pcap_cplane_commit_pusch(snap);
    return 0;
  }
  return SECTION_ERR_TOO_SLOW;
}

// Returns a free job for PRACH section section_id of stream aarx starting at start_symbol; the caller fills it and
// queues it in prach_ready_jobs. Sections starting at different symbols are
// TDM occasions, one job each. nr-oru extracts a single FDM occasion, so a second section starting at the same symbol
// is unsupported. Returns NULL for such a section, a duplicate or a full pool, with its SECTION_ERR_* flag added to
// errors.
static prach_job_t *add_prach_job(oru_packet_processor_context_t *ctx,
                                  int slot_in_frame,
                                  int aarx,
                                  uint64_t start_symbol,
                                  int section_id,
                                  unsigned *errors)
{
  prach_cplane_entry_t *entry = &ctx->prach_cplane[slot_in_frame % PRACH_SLOT_DEPTH][aarx];
  // The recorded sections all belong to one slot
  if (entry->num > 0 && entry->start_symbol[0] / NR_SYMBOLS_PER_SLOT != start_symbol / NR_SYMBOLS_PER_SLOT)
    entry->num = 0;
  for (int i = 0; i < entry->num; i++) {
    if (entry->start_symbol[i] != start_symbol)
      continue;
    if (entry->section_id[i] == section_id) {
      *errors |= SECTION_ERR_DUP;
      RATELIMIT(PRACH_ERR_LOG_RATELIMIT, {
        LOG_W(HW,
              "PRACH CP: Duplicate section %d for slot %d, aarx %d, start_symbol %lu\n",
              section_id,
              slot_in_frame,
              aarx,
              start_symbol);
      });
    } else {
      *errors |= SECTION_ERR_PRACH_FDM;
      RATELIMIT(PRACH_ERR_LOG_RATELIMIT, {
        LOG_W(HW,
              "PRACH CP: Section %d is a second FDM occasion (section %d) for slot %d, aarx %d, start_symbol %lu: only one "
              "is supported\n",
              section_id,
              entry->section_id[i],
              slot_in_frame,
              aarx,
              start_symbol);
      });
    }
    return NULL;
  }
  prach_job_t *job;
  if (entry->num == MAX_PRACH_JOBS || rte_ring_dequeue(ctx->prach_free_jobs, (void **)&job) != 0) {
    *errors |= SECTION_ERR_PRACH_POOL;
    return NULL;
  }
  entry->start_symbol[entry->num] = start_symbol;
  entry->section_id[entry->num] = section_id;
  entry->num++;
  job->slot_in_frame = slot_in_frame;
  job->aarx = aarx;
  job->served = false;
  return job;
}

// Moves the PRACH jobs that the C-Plane thread queued to the reader's table. A job of another slot releases the jobs of
// its table entry, and counts the jobs that write_prach_iq() did not serve.
static void take_prach_jobs(oru_packet_processor_context_t *ctx)
{
  prach_job_t *job;
  while (rte_ring_dequeue(ctx->prach_ready_jobs, (void **)&job) == 0) {
    prach_rx_entry_t *entry = &ctx->prach_rx[job->slot_in_frame % PRACH_SLOT_DEPTH][job->aarx];
    if (entry->num > 0
        && entry->jobs[0]->start_absolute_symbol / NR_SYMBOLS_PER_SLOT != job->start_absolute_symbol / NR_SYMBOLS_PER_SLOT) {
      for (int i = 0; i < entry->num; i++) {
        if (!entry->jobs[i]->served)
          ctx->thread_safe_stats.prach_sections_unserved++;
        rte_ring_enqueue(ctx->prach_free_jobs, (void *)entry->jobs[i]);
      }
      entry->num = 0;
    }
    // add_prach_job() queues at most MAX_PRACH_JOBS jobs for one slot and stream
    DevAssert(entry->num < MAX_PRACH_JOBS);
    entry->jobs[entry->num++] = job;
  }
}

// The PRACH job of stream aarx whose symbols contain symbol, or another job of the slot when none does, or NULL
static prach_job_t *find_prach_job(oru_packet_processor_context_t *ctx, int slot_in_frame, int aarx, uint64_t symbol)
{
  take_prach_jobs(ctx);
  const prach_rx_entry_t *entry = &ctx->prach_rx[slot_in_frame % PRACH_SLOT_DEPTH][aarx];
  prach_job_t *found = NULL;
  for (int i = 0; i < entry->num; i++) {
    prach_job_t *job = entry->jobs[i];
    if (symbol >= job->start_absolute_symbol && symbol < job->start_absolute_symbol + job->num_symbols)
      return job;
    found = job;
  }
  return found;
}

// Registers one Type 3 section of a PRACH C-Plane message for PRACH flow, starting at start_symbol, with its dynamic
// weights. Returns the SECTION_ERR_* flags of the section.
static unsigned add_prach_section(oru_packet_processor_context_t *ctx,
                                  const struct xran_cp_radioapp_section3_header *hdr,
                                  const struct xran_cp_radioapp_section3 *section,
                                  oru_flow_t flow,
                                  int slot_in_frame,
                                  uint64_t start_symbol,
                                  int num_prb,
                                  const oru_bfw_set_t *bfw,
                                  oru_pcap_cplane_snap_t *snap)
{
  unsigned errors = 0;
  prach_job_t *job = add_prach_job(ctx, slot_in_frame, flow.index, start_symbol, section->hdr.u1.common.sectionId, &errors);
  if (job == NULL)
    return errors;
  job->start_absolute_symbol = start_symbol;
  job->num_symbols = section->hdr.u.s3.numSymbol;
  job->section_id = section->hdr.u1.common.sectionId;
  job->num_prb = num_prb;
  job->start_prb = section->hdr.u1.common.startPrbc;
  job->filter_id = hdr->cmnhdr.field.filterIndex;
  job->beam_id = section->hdr.u.s3.beamId;
  job->bfw = *bfw;
  const fh_comp_t comp = ul_compression(ctx, &hdr->udComp, true);
  job->comp_method = comp.method;
  job->iq_width = comp.iq_width;
  job->eaxc = flow.eaxc;
  // The pool is smaller than the ring
  int ret = rte_ring_enqueue(ctx->prach_ready_jobs, (void *)job);
  AssertFatal(ret == 0, "Failed to enqueue PRACH job to prach_ready_jobs ring\n");
  RATELIMIT(PRACH_ERR_LOG_RATELIMIT, {
    LOG_A(HW, "PRACH JOB added slot_in_frame %d, aarx %d, target_absolute_symbol %lu\n", slot_in_frame, flow.index, start_symbol);
  });
  oru_pcap_cplane_commit_prach(snap);
  return 0;
}

// Counts the SECTION_ERR_* flags of a Type 3 message's sections, once each
static void count_prach_errors(oru_packet_processor_context_t *ctx, unsigned errors)
{
  if (errors & SECTION_ERR_DUP) {
    ctx->stats.cplane_err_dup++;
    ctx->stats.cplane_err_dup_prach++;
  }
  if (errors & SECTION_ERR_PRACH_FDM)
    ctx->stats.prach_fdm_unsupported++;
  if (errors & SECTION_ERR_PRACH_POOL)
    ctx->stats.prach_jobs_pool_exhausted++;
}

static const uint8_t *parse_section_extensions(oru_packet_processor_context_t *ctx,
                                               const uint8_t *ext,
                                               const uint8_t *end,
                                               bool ef,
                                               uint16_t beam_id,
                                               int start_prb,
                                               int num_prb,
                                               oru_bfw_set_t *bfw);

void handle_prach_cplane_packet(oru_packet_processor_context_t *ctx,
                                void *pkt,
                                struct xran_cp_radioapp_section3_header *hdr,
                                oru_flow_t flow,
                                oru_pcap_cplane_snap_t *snap)
{
  if (hdr->cmnhdr.numOfSections == 0) {
    ctx->stats.cplane_err_hdr++;
    RATELIMIT(PRACH_ERR_LOG_RATELIMIT, { LOG_W(HW, "PRACH CP: numOfSections is 0\n"); });
    return;
  }
  hdr->timeOffset = rte_be_to_cpu_16(hdr->timeOffset);
  hdr->cpLength = rte_be_to_cpu_16(hdr->cpLength);

  uint8_t *sect = (void *)rte_pktmbuf_adj(pkt, sizeof(struct xran_cp_radioapp_section3_header));
  if (sect == NULL) {
    ctx->stats.cplane_err_hdr++;
    RATELIMIT(PRACH_ERR_LOG_RATELIMIT, { LOG_W(HW, "PRACH CP: Failed to adjust mbuf for section3 header\n"); });
    return;
  }
  const uint8_t *end = sect + rte_pktmbuf_data_len((struct rte_mbuf *)pkt);
  if (flow.index < 0) {
    ctx->stats.invalid_eaxc_id++;
    RATELIMIT(PRACH_ERR_LOG_RATELIMIT, { LOG_W(HW, "PRACH CP: eAxC 0x%04x is not a PRACH stream\n", flow.eaxc); });
    return;
  }
  // only none, BFP, block scaling and u-law are supported
  if (!ctx->static_iq_width && hdr->udComp.udCompMeth > FH_COMP_ULAW) {
    ctx->stats.cplane_err_comp_meth++;
    return;
  }

  int slot_in_frame = hdr->cmnhdr.field.slotId + hdr->cmnhdr.field.subframeId * (1 << ctx->numerology);
  int32_t diff = cplane_symbol_diff(ctx, &hdr->cmnhdr);
  fh_histogram_count(&ctx->stats.prach_cplane_hist, diff);
  uint64_t target_absolute_symbol = ctx->current_absolute_symbol + diff;

  if (slot_in_frame < 0 || slot_in_frame >= FH_MAX_SLOTS_PER_FRAME) {
    RATELIMIT(PRACH_ERR_LOG_RATELIMIT, { LOG_W(HW, "PRACH CP: Invalid slot_in_frame %d\n", slot_in_frame); });
    return;
  }

  // As for Type 1: the next section starts where the previous one's extension chain ends, only the first citation of a
  // sectionId is used, and section errors are counted once for the message
  unsigned errors = 0;
  uint8_t cited[NUM_SECTION_IDS / 8] = {0};
  for (int i = 0; i < hdr->cmnhdr.numOfSections; i++) {
    if ((size_t)(end - sect) < sizeof(struct xran_cp_radioapp_section3)) {
      ctx->stats.cplane_err_hdr++;
      RATELIMIT(PRACH_ERR_LOG_RATELIMIT,
                { LOG_W(HW, "PRACH CP: Section %d of %d past the end of the message\n", i, hdr->cmnhdr.numOfSections); });
      break;
    }
    struct xran_cp_radioapp_section3 *section = (struct xran_cp_radioapp_section3 *)sect;
    xran_swap_be64_inplace(section);
    // Type 3 PRBs are in the SCS of frameStructure (O-RAN CUS 7.5.2.13), taken to be the carrier's: PRACH formats with
    // another SCS aren't supported. numPrbc 0 is then all carrier PRBs (7.5.3.6).
    const int num_prb = section->hdr.u1.common.numPrbc == 0 ? ctx->num_prb : section->hdr.u1.common.numPrbc;
    // ext1/ext11 weights are stored as for Type 1
    oru_bfw_set_t bfw;
    const uint8_t *next = parse_section_extensions(ctx,
                                                   sect + sizeof(*section),
                                                   end,
                                                   section->hdr.u.s3.ef,
                                                   section->hdr.u.s3.beamId,
                                                   section->hdr.u1.common.startPrbc,
                                                   num_prb,
                                                   &bfw);
    const uint16_t section_id = section->hdr.u1.common.sectionId;
    if (section_id != SECTION_ID_UNCOUPLED && fh_bitmap_test(cited, section_id)) {
      ctx->stats.cplane_section_repeated++;
    } else {
      fh_bitmap_set(cited, section_id);
      errors |= add_prach_section(ctx, hdr, section, flow, slot_in_frame, target_absolute_symbol, num_prb, &bfw, snap);
    }
    // A malformed chain hides where the next section starts
    if (next == NULL)
      break;
    sect = (uint8_t *)next;
  }
  count_prach_errors(ctx, errors);
}

// Counts a malformed section extension against its type
static void count_section_ext_error(oru_packet_processor_context_t *ctx, uint8_t ext_type)
{
  switch (ext_type) {
    case XRAN_CP_SECTIONEXTCMD_1:
      ctx->stats.cplane_err_sect_ext1++;
      break;
    case XRAN_CP_SECTIONEXTCMD_11:
      ctx->stats.cplane_err_sect_ext11++;
      break;
    default:
      ctx->stats.cplane_err_sect_ext_other++;
      break;
  }
}

// Current weights of beam_id
static oru_bfw_ref_t bfw_lookup(const oru_packet_processor_context_t *ctx, uint16_t beam_id)
{
  oru_bfw_ref_t ref = {.beam_id = beam_id};
  uint16_t slot = ctx->bfw_beam_slot[beam_id];
  if (slot != ORU_BFW_NO_SLOT) {
    ref.slot = slot;
    ref.gen = atomic_load_explicit(&ctx->bfw_slots[slot].gen, memory_order_relaxed);
  }
  return ref;
}

// Stores the n weights w for beam_id. beamId 0 is no beamforming (CUS 7.5.3.9).
static oru_bfw_ref_t bfw_store(oru_packet_processor_context_t *ctx, uint16_t beam_id, const c16_t *w, int n)
{
  oru_bfw_ref_t ref = {.beam_id = beam_id};
  if (beam_id == 0)
    return ref;
  size_t size = n * sizeof(*w);
  uint16_t cur = ctx->bfw_beam_slot[beam_id];
  // Resending the same weights is not an update (CUS 12.4.3.1)
  if (cur != ORU_BFW_NO_SLOT && ctx->bfw_slots[cur].n == n && memcmp(ctx->bfw_slots[cur].w, w, size) == 0)
    return bfw_lookup(ctx, beam_id);
  // At most ORU_BFW_NUM_BEAM_IDS - 1 slots hold current weights
  DevAssert(ctx->bfw_free_count > 0);
  uint16_t slot = ctx->bfw_free[ctx->bfw_free_head];
  ctx->bfw_free_head = (ctx->bfw_free_head + 1) % ORU_BFW_SLOTS;
  ctx->bfw_free_count--;
  if (cur != ORU_BFW_NO_SLOT) {
    ctx->bfw_free[(ctx->bfw_free_head + ctx->bfw_free_count) % ORU_BFW_SLOTS] = cur;
    ctx->bfw_free_count++;
  }
  if (++ctx->bfw_gen == 0)
    ctx->bfw_gen = 1;
  oru_bfw_slot_t *s = &ctx->bfw_slots[slot];
  atomic_store_explicit(&s->gen, 0, memory_order_relaxed);
  atomic_thread_fence(memory_order_release);
  s->n = n;
  memcpy(s->w, w, size);
  atomic_store_explicit(&s->gen, ctx->bfw_gen, memory_order_release);
  ctx->bfw_beam_slot[beam_id] = slot;
  ctx->stats.bfw_updates++;
  ref.slot = slot;
  ref.gen = ctx->bfw_gen;
  return ref;
}

// Reserves n bundle ring entries and returns the position of the first
static uint32_t bfw_ring_reserve(oru_packet_processor_context_t *ctx, int n)
{
  uint32_t first = atomic_load_explicit(&ctx->bfw_ring_reserve, memory_order_relaxed);
  atomic_store_explicit(&ctx->bfw_ring_reserve, first + n, memory_order_relaxed);
  atomic_thread_fence(memory_order_release);
  return first;
}

static inline oru_bfw_ref_t *bfw_ring_entry(oru_packet_processor_context_t *ctx, uint32_t pos)
{
  return &ctx->bfw_ring[pos % ORU_BFW_RING_SIZE];
}

// One bundle covering the section, for the weights ref
static oru_bfw_set_t bfw_section_set(oru_packet_processor_context_t *ctx, int start_prb, int num_prb, oru_bfw_ref_t ref)
{
  oru_bfw_set_t set = {0};
  if (ref.gen == 0)
    return set;
  set.first = bfw_ring_reserve(ctx, 1);
  *bfw_ring_entry(ctx, set.first) = ref;
  set.num_bundles = 1;
  set.bundle_prbs = num_prb;
  set.first_prb = start_prb;
  return set;
}

// SE11 bundles: their weights are stored for their beamIds (CUS 7.9.4.1)
static oru_bfw_set_t bfw_ext11_set(oru_packet_processor_context_t *ctx,
                                   int start_prb,
                                   const xran_bfw_ext11_hdr_t *hdr,
                                   int num_bundles,
                                   int n_weights)
{
  oru_bfw_set_t set = {.num_bundles = num_bundles, .bundle_prbs = hdr->numBundPrb, .first_prb = start_prb - hdr->bundleOffset};
  set.first = bfw_ring_reserve(ctx, num_bundles);
  for (int b = 0; b < num_bundles; b++) {
    uint16_t beam_id = ctx->ext11_beam_ids[b];
    *bfw_ring_entry(ctx, set.first + b) =
        hdr->disableBFWs ? bfw_lookup(ctx, beam_id) : bfw_store(ctx, beam_id, &ctx->ext11_weights[b * n_weights], n_weights);
  }
  return set;
}

// Decodes the weights of an ext1 of ext_len bytes and stores them for beam_id. Without configured weights it only counts
// the ext1. Returns false if the weights don't decode.
static bool parse_section_ext1(oru_packet_processor_context_t *ctx, uint16_t beam_id, const uint8_t *ext, size_t ext_len)
{
  ctx->stats.cplane_ext1_received++;
  if (ctx->num_bfw_counts == 0)
    return true;
  c16_t weights[ORU_MAX_BF_WEIGHTS];
  // The first count whose length fits; another error is the same for every count
  for (int c = 0; c < ctx->num_bfw_counts; c++) {
    const int n = ctx->bfw_counts[c];
    xran_ext_err_t err = xran_decode_bfw_ext1(ext, ext_len, n, weights);
    if (err == XRAN_EXT_ERR_EXT_LEN)
      continue;
    if (err != XRAN_EXT_OK)
      return false;
    bfw_store(ctx, beam_id, weights, n);
    return true;
  }
  return false;
}

// Decodes the beamIds and weights of an ext11 of ext_len bytes for a section of num_prb PRBs from start_prb and stores each
// bundle's weights for its beamId; *bfw gets the bundles. Without configured weights it only counts the ext11. Returns
// false if the extension doesn't decode.
static bool parse_section_ext11(oru_packet_processor_context_t *ctx,
                                int start_prb,
                                const uint8_t *ext,
                                size_t ext_len,
                                int num_prb,
                                oru_bfw_set_t *bfw)
{
  ctx->stats.cplane_ext11_received++;
  if (ctx->num_bfw_counts == 0)
    return true;
  xran_bfw_ext11_hdr_t hdr;
  int num_bundles;
  // The first count whose length fits; another error is the same for every count
  for (int c = 0; c < ctx->num_bfw_counts; c++) {
    const int n = ctx->bfw_counts[c];
    xran_ext_err_t err = xran_decode_bfw_ext11(ext,
                                               ext_len,
                                               num_prb,
                                               n,
                                               ctx->ext11_max_bundles,
                                               &hdr,
                                               &num_bundles,
                                               ctx->ext11_beam_ids,
                                               ctx->ext11_weights);
    if (err == XRAN_EXT_ERR_EXT_LEN)
      continue;
    if (err != XRAN_EXT_OK)
      return false;
    *bfw = bfw_ext11_set(ctx, start_prb, &hdr, num_bundles, n);
    return true;
  }
  return false;
}

// Walks the extension chain in [ext, end) of a section of num_prb PRBs from start_prb, with the given beamId and ef,
// counting malformed ext1, ext11 and other extensions, and a chain that ends before an extension its ef promised. Returns
// the end of the chain, or NULL at the first error, since the rest of the chain can't be located. A decoded ext11 sets
// *bfw. Otherwise *bfw gets the weights stored for beam_id, by an ext1 of this section or an earlier one.
static const uint8_t *parse_section_extensions(oru_packet_processor_context_t *ctx,
                                               const uint8_t *ext,
                                               const uint8_t *end,
                                               bool ef,
                                               uint16_t beam_id,
                                               int start_prb,
                                               int num_prb,
                                               oru_bfw_set_t *bfw)
{
  *bfw = (oru_bfw_set_t){0};

  // Walk the extension chain until ef is 0
  while (ef) {
    if (ext >= end) {
      ctx->stats.cplane_err_sect_ext_chain++;
      ext = NULL;
      break;
    }
    // extType/ef are in the first byte, followed by an 8- or 16-bit extLen (4-byte words)
    uint8_t ext_type = ext[0] & 0x7F;
    ef = ext[0] & 0x80;
    size_t ext_len;
    if (xran_section_ext_len(ext_type, ext, end - ext, &ext_len) != XRAN_EXT_OK) {
      count_section_ext_error(ctx, ext_type);
      ext = NULL;
      break;
    }
    bool valid = true;
    switch (ext_type) {
      case XRAN_CP_SECTIONEXTCMD_1:
        valid = parse_section_ext1(ctx, beam_id, ext, ext_len);
        break;
      case XRAN_CP_SECTIONEXTCMD_11:
        valid = parse_section_ext11(ctx, start_prb, ext, ext_len, num_prb, bfw);
        break;
      default: // skipped
        break;
    }
    if (!valid) {
      count_section_ext_error(ctx, ext_type);
      ext = NULL;
      break;
    }
    ext += ext_len;
  }
  if (bfw->num_bundles == 0 && ctx->num_bfw_counts > 0)
    *bfw = bfw_section_set(ctx, start_prb, num_prb, bfw_lookup(ctx, beam_id));
  return ext;
}

// Counts the SECTION_ERR_* flags of a Type 1 message's sections, once each
static void count_section1_errors(oru_packet_processor_context_t *ctx, unsigned errors, bool is_dl)
{
  if (errors & SECTION_ERR_EARLY)
    ctx->stats.cplane_err_early++;
  if (errors & SECTION_ERR_LATE)
    ctx->stats.cplane_err_late++;
  if (errors & SECTION_ERR_DUP) {
    ctx->stats.cplane_err_dup++;
    if (is_dl)
      ctx->stats.cplane_err_dup_dl++;
  }
  if (errors & SECTION_ERR_TOO_SLOW)
    ctx->stats.application_too_slow++;
  if (errors & SECTION_ERR_STREAM_POOL)
    ctx->stats.dl_stream_pool_exhausted++;
  if (errors & SECTION_ERR_STREAM_SECTIONS)
    ctx->stats.dl_stream_sections_exhausted++;
  if (errors & SECTION_ERR_NUM_SYMBOLS)
    ctx->stats.ul_cplane_err_invalid_num_symbols++;
  if (errors & SECTION_ERR_TDD) {
    if (is_dl)
      ctx->stats.dl_tdd_mismatch++;
    else
      ctx->stats.ul_tdd_mismatch++;
  }
}

// Registers the sections of a Section Type 1 C-Plane message. Timing, TDD and eAxC are message fields, so they are
// checked and counted once per message, not once per section.
static void handle_section1_message(oru_packet_processor_context_t *ctx,
                                    void *pkt,
                                    struct xran_cp_radioapp_section1_header *hdr,
                                    oru_flow_t flow,
                                    oru_pcap_cplane_snap_t *snap)
{
  uint8_t *sect = (void *)rte_pktmbuf_adj(pkt, sizeof(struct xran_cp_radioapp_section1_header));
  if (sect == NULL) {
    ctx->stats.cplane_err_hdr++;
    return;
  }
  const uint8_t *end = sect + rte_pktmbuf_data_len((struct rte_mbuf *)pkt);
  const bool is_dl = hdr->cmnhdr.field.dataDirection == XRAN_DIR_DL;
  if (is_dl)
    ctx->stats.cplane_received_dl++;
  else
    ctx->stats.cplane_received_ul++;
  if (flow.kind == ORU_EAXC_SRS)
    ctx->stats.cplane_received_srs++;
  if (hdr->cmnhdr.numOfSections == 0) {
    ctx->stats.cplane_err_hdr++;
    RATELIMIT(CPLANE_ERR_LOG_RATELIMIT, { LOG_W(HW, "%s CP: numOfSections is 0\n", is_dl ? "DL" : "UL"); });
    return;
  }
  if (flow.index < 0) {
    // Wire-controlled field - drop rather than let a malformed/out-of-range packet crash the process.
    ctx->stats.invalid_eaxc_id++;
    return;
  }
  // only none, BFP, block scaling and u-law are supported; DL takes its compression from the U-Plane
  if (!is_dl && !ctx->static_iq_width && hdr->udComp.udCompMeth > FH_COMP_ULAW) {
    ctx->stats.cplane_err_comp_meth++;
    return;
  }
  const int32_t diff = cplane_symbol_diff(ctx, &hdr->cmnhdr);
  fh_histogram_count(is_dl ? &ctx->stats.dl_cplane_hist : &ctx->stats.ul_cplane_hist, diff);
  if (diff > (int32_t)ctx->T2a_max_cp_sym_diff) {
    ctx->stats.cplane_err_early++;
    return;
  }
  if (diff < (int32_t)ctx->T2a_min_cp_sym_diff) {
    ctx->stats.cplane_err_late++;
    return;
  }
  const uint64_t target_absolute_symbol = ctx->current_absolute_symbol + diff;
  uint8_t *bitmask = is_dl ? ctx->dl_symbol_bitmask : ctx->ul_symbol_bitmask;
  if (!fh_bitmap_test(bitmask, target_absolute_symbol % ctx->symbol_bitmask_length)) {
    if (is_dl)
      ctx->stats.dl_tdd_mismatch++;
    else
      ctx->stats.ul_tdd_mismatch++;
    return;
  }

  // Section errors are counted once for the message too
  unsigned errors = 0;
  // O-RAN CUS 7.5.3.1: a sectionId may be cited more than once in a message, with complementary reMasks and
  // different beams. Per-RE beams aren't supported, so only the first citation is used.
  uint8_t cited[NUM_SECTION_IDS / 8] = {0};
  // O-RAN CUS 7.5.3.3: the message keeps a symbol number that starts at startSymbolId. symInc = 1 moves it to the
  // symbol after the previous section's last symbol, for this section and the next ones (e.g. OAI DU
  // RunSlotPrbMapBySymbol: one section per symbol, all in one message). symbolMask (ext 6/12/19) isn't supported.
  int symbol_offset = 0;
  int prev_num_symbols = 1;
  // Each section is followed by its own extension chain, so the next section starts where that chain ends
  for (int i = 0; i < hdr->cmnhdr.numOfSections; i++) {
    if ((size_t)(end - sect) < sizeof(struct xran_cp_radioapp_section1)) {
      ctx->stats.cplane_err_hdr++;
      break;
    }
    struct xran_cp_radioapp_section1 *section = (struct xran_cp_radioapp_section1 *)sect;
    xran_swap_be64_inplace(section);
    int num_prb = section->hdr.u1.common.numPrbc == 0 ? ctx->num_prb : section->hdr.u1.common.numPrbc;
    oru_bfw_set_t bfw;
    const uint8_t *next = parse_section_extensions(ctx,
                                                   sect + sizeof(*section),
                                                   end,
                                                   section->hdr.u.s1.ef,
                                                   section->hdr.u.s1.beamId,
                                                   section->hdr.u1.common.startPrbc,
                                                   num_prb,
                                                   &bfw);
    const uint16_t section_id = section->hdr.u1.common.sectionId;
    if (section->hdr.u1.common.symInc)
      symbol_offset += prev_num_symbols;
    prev_num_symbols = section->hdr.u.s1.numSymbol > 0 ? section->hdr.u.s1.numSymbol : 1;
    if (section_id != SECTION_ID_UNCOUPLED && fh_bitmap_test(cited, section_id)) {
      ctx->stats.cplane_section_repeated++;
    } else if (!fh_bitmap_test(bitmask, (target_absolute_symbol + symbol_offset) % ctx->symbol_bitmask_length)) {
      // Only the message's first symbol passed the TDD check above
      errors |= SECTION_ERR_TDD;
    } else {
      fh_bitmap_set(cited, section_id);
      if (is_dl)
        errors |= handle_dl_cplane_section(ctx, section, flow.index, diff + symbol_offset, &bfw);
      else
        errors |= handle_ul_cplane_section(ctx, hdr, section, flow, target_absolute_symbol + symbol_offset, &bfw, snap);
    }
    // A malformed chain hides where the next section starts
    if (next == NULL)
      break;
    sect = (uint8_t *)next;
  }
  count_section1_errors(ctx, errors, is_dl);
}

void handle_cplane_packet(void *context, void *pkt)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  oru_pcap_cplane_snap_t snap = {0};
  oru_pcap_cplane_begin(pkt, &snap);
  struct xran_ecpri_hdr *ecpri_hdr;
  struct xran_recv_packet_info xran_recv_packet_info;
  int ret = xran_parse_ecpri_hdr(pkt, &ecpri_hdr, &xran_recv_packet_info);
  if (ret != 0) {
    rte_pktmbuf_free(pkt);
    return;
  }
  const uint16_t eaxc = rte_be_to_cpu_16(ecpri_hdr->ecpri_xtc_id);
  ctx->stats.total_cplane++;
  struct xran_cp_radioapp_common_header *apphdr = (void *)rte_pktmbuf_adj(pkt, sizeof(struct xran_ecpri_hdr));
  if (apphdr == NULL) {
    ctx->stats.cplane_err_hdr++;
    rte_pktmbuf_free(pkt);
    return;
  }
  apphdr->field.all_bits = rte_be_to_cpu_32(apphdr->field.all_bits);
  if (apphdr->field.payloadVer != XRAN_PAYLOAD_VER) {
    ctx->stats.cplane_err_ver++;
    rte_pktmbuf_free(pkt);
    return;
  }

  switch (apphdr->sectionType) {
    case XRAN_CP_SECTIONTYPE_1: {
      const bool is_dl = apphdr->field.dataDirection == XRAN_DIR_DL;
      const oru_flow_t flow = oru_eaxc_classify(&ctx->eaxc_map, false, is_dl, eaxc);
      handle_section1_message(ctx, pkt, (struct xran_cp_radioapp_section1_header *)apphdr, flow, &snap);
      rte_pktmbuf_free(pkt);
      return;
    }
    case XRAN_CP_SECTIONTYPE_3: {
      ctx->stats.cplane_received_prach++;
      struct xran_cp_radioapp_section3_header *hdr = (struct xran_cp_radioapp_section3_header *)apphdr;
      handle_prach_cplane_packet(ctx, pkt, hdr, oru_eaxc_classify(&ctx->eaxc_map, true, false, eaxc), &snap);
      rte_pktmbuf_free(pkt);
      return;
    }
    default:
      ctx->stats.cplane_received_other++;
      rte_pktmbuf_free(pkt);
      return;
  }
}

void print_packet_processor_stats(void *context)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  if (ctx == NULL)
    return;

  LOG_I(HW, "ORU Packet Processor Stats:\n");
  LOG_I(HW,
        "  Total C-Plane Packets received: %lu (DL: %lu, UL: %lu of which SRS: %lu, PRACH: %lu, Other: %lu)\n",
        ctx->stats.total_cplane,
        ctx->stats.cplane_received_dl,
        ctx->stats.cplane_received_ul,
        ctx->stats.cplane_received_srs,
        ctx->stats.cplane_received_prach,
        ctx->stats.cplane_received_other);
  LOG_I(HW, "  Total U-Plane Packets received: %lu\n", ctx->stats.total_uplane_received);
  LOG_I(HW, "  Total U-Plane Packets sent: %lu\n", ctx->thread_safe_stats.total_uplane_sent);
  if (ctx->thread_safe_stats.uplane_tx_dropped > 0)
    LOG_W(HW, "  U-Plane Packets dropped at transmit: %lu\n", ctx->thread_safe_stats.uplane_tx_dropped);
  if (ctx->thread_safe_stats.ul_uplane_ota_delay_count > 0)
    LOG_I(HW,
          "  UL U-Plane OTA delay (mean symbols): %.2f (%lu packets)\n",
          (double)(int64_t)ctx->thread_safe_stats.ul_uplane_ota_delay_sum
              / (double)ctx->thread_safe_stats.ul_uplane_ota_delay_count,
          (uint64_t)ctx->thread_safe_stats.ul_uplane_ota_delay_count);

  if (ctx->stats.cplane_err_hdr > 0)
    LOG_I(HW, "  C-Plane Header Errors: %lu\n", ctx->stats.cplane_err_hdr);
  if (ctx->stats.cplane_err_ver > 0)
    LOG_I(HW, "  C-Plane Protocol Version Errors: %lu\n", ctx->stats.cplane_err_ver);
  if (ctx->stats.cplane_err_early > 0)
    LOG_I(HW, "  C-Plane Timing Early Errors: %lu\n", ctx->stats.cplane_err_early);
  if (ctx->stats.cplane_err_late > 0)
    LOG_I(HW, "  C-Plane Timing Late Errors: %lu\n", ctx->stats.cplane_err_late);
  if (ctx->stats.cplane_err_dup > 0)
    LOG_I(HW,
          "  C-Plane Duplicate Packet Errors: %lu (DL: %lu, UL: %lu, PRACH: %lu)\n",
          ctx->stats.cplane_err_dup,
          ctx->stats.cplane_err_dup_dl,
          ctx->stats.cplane_err_dup_ul,
          ctx->stats.cplane_err_dup_prach);
  if (ctx->stats.cplane_section_repeated > 0)
    LOG_I(HW, "  C-Plane Repeated sectionIds (first citation used): %lu\n", ctx->stats.cplane_section_repeated);
  if (ctx->stats.uplane_err_early > 0)
    LOG_I(HW, "  U-Plane Timing Early Errors: %lu\n", ctx->stats.uplane_err_early);
  if (ctx->stats.uplane_err_late > 0)
    LOG_I(HW, "  U-Plane Timing Late Errors: %lu\n", ctx->stats.uplane_err_late);
  if (ctx->stats.uplane_err_dup > 0)
    LOG_I(HW, "  U-Plane Duplicate Packet Errors: %lu\n", ctx->stats.uplane_err_dup);
  if (ctx->stats.uplane_missing_cplane > 0)
    LOG_I(HW, "  U-Plane Missing C-Plane Errors: %lu\n", ctx->stats.uplane_missing_cplane);
  if (ctx->stats.dl_stream_pool_exhausted > 0)
    LOG_I(HW, "  DL Stream Pool Exhausted Errors: %lu\n", ctx->stats.dl_stream_pool_exhausted);
  if (ctx->stats.dl_stream_sections_exhausted > 0)
    LOG_I(HW, "  DL Stream Sections Exhausted Errors: %lu\n", ctx->stats.dl_stream_sections_exhausted);
  if (ctx->stats.dl_fragments_pool_exhausted > 0)
    LOG_I(HW, "  DL Fragment Pool Exhausted Errors: %lu\n", ctx->stats.dl_fragments_pool_exhausted);
  if (ctx->stats.invalid_eaxc_id > 0)
    LOG_I(HW, "  Invalid Eaxc/Antenna ID Errors: %lu\n", ctx->stats.invalid_eaxc_id);
  if (ctx->stats.dl_tdd_mismatch + ctx->thread_safe_stats.dl_tdd_mismatch > 0)
    LOG_I(HW, "  DL TDD Mismatch Errors: %lu\n", ctx->stats.dl_tdd_mismatch + ctx->thread_safe_stats.dl_tdd_mismatch);
  if (ctx->stats.ul_tdd_mismatch + ctx->thread_safe_stats.ul_tdd_mismatch > 0)
    LOG_I(HW, "  UL TDD Mismatch Errors: %lu\n", ctx->stats.ul_tdd_mismatch + ctx->thread_safe_stats.ul_tdd_mismatch);
  if (ctx->stats.ul_cplane_missing + ctx->thread_safe_stats.ul_cplane_missing > 0)
    LOG_I(HW, "  UL C-Plane Missing Errors: %lu\n", ctx->stats.ul_cplane_missing + ctx->thread_safe_stats.ul_cplane_missing);
  if (ctx->stats.ul_cplane_err_invalid_num_symbols > 0)
    LOG_I(HW, "  UL C-Plane Invalid numSymbol Errors: %lu\n", ctx->stats.ul_cplane_err_invalid_num_symbols);
  if (ctx->stats.prach_cplane_missing + ctx->thread_safe_stats.prach_cplane_missing > 0)
    LOG_I(HW,
          "  PRACH C-Plane Missing Errors: %lu (Never Received: %lu, Stale: %lu, Early: %lu)\n",
          ctx->stats.prach_cplane_missing + ctx->thread_safe_stats.prach_cplane_missing,
          ctx->stats.prach_cplane_missing_inactive + ctx->thread_safe_stats.prach_cplane_missing_inactive,
          ctx->stats.prach_cplane_missing_stale + ctx->thread_safe_stats.prach_cplane_missing_stale,
          ctx->stats.prach_cplane_missing_early + ctx->thread_safe_stats.prach_cplane_missing_early);
  if (ctx->stats.prach_cplane_missing_ant + ctx->thread_safe_stats.prach_cplane_missing_ant > 0)
    LOG_I(HW,
          "  PRACH Ant C-Plane Missing Errors: %lu\n",
          ctx->stats.prach_cplane_missing_ant + ctx->thread_safe_stats.prach_cplane_missing_ant);
  if (ctx->stats.prach_out_of_mbufs + ctx->thread_safe_stats.prach_out_of_mbufs > 0)
    LOG_I(HW, "  PRACH Out Of Mbufs Errors: %lu\n", ctx->stats.prach_out_of_mbufs + ctx->thread_safe_stats.prach_out_of_mbufs);
  if (ctx->stats.prach_jobs_pool_exhausted + ctx->thread_safe_stats.prach_jobs_pool_exhausted > 0)
    LOG_I(HW,
          "  PRACH Jobs Pool Exhausted Errors: %lu\n",
          ctx->stats.prach_jobs_pool_exhausted + ctx->thread_safe_stats.prach_jobs_pool_exhausted);
  if (ctx->stats.prach_fdm_unsupported > 0)
    LOG_I(HW, "  PRACH Sections Dropped As Second FDM Occasion: %lu\n", ctx->stats.prach_fdm_unsupported);
  if (ctx->thread_safe_stats.prach_sections_unserved > 0)
    LOG_I(HW, "  PRACH Sections Never Served: %lu\n", ctx->thread_safe_stats.prach_sections_unserved);
  if (ctx->stats.out_of_mbufs + ctx->thread_safe_stats.out_of_mbufs > 0)
    LOG_I(HW, "  Out Of Mbufs Errors: %lu\n", ctx->stats.out_of_mbufs + ctx->thread_safe_stats.out_of_mbufs);
  if (ctx->stats.application_too_slow > 0)
    LOG_I(HW, "  Application Too Slow Errors: %lu\n", ctx->stats.application_too_slow);
  if (ctx->stats.bfw_updates > 0)
    LOG_I(HW, "  Beamforming Weight Updates: %lu\n", ctx->stats.bfw_updates);
  if (ctx->thread_safe_stats.bfw_stale > 0)
    LOG_I(HW, "  Beamforming Weights Stale Errors: %lu\n", (uint64_t)ctx->thread_safe_stats.bfw_stale);

  fh_histogram_print("DL C-Plane", &ctx->stats.dl_cplane_hist, ctx->T2a_max_cp_sym_diff, ctx->T2a_min_cp_sym_diff);
  fh_histogram_print("DL U-Plane", &ctx->stats.dl_uplane_hist, ctx->T2a_max_up_dl_sym_diff, ctx->T2a_min_up_dl_sym_diff);
  fh_histogram_print("UL C-Plane", &ctx->stats.ul_cplane_hist, ctx->T2a_max_cp_sym_diff, ctx->T2a_min_cp_sym_diff);
  fh_histogram_print("PRACH C-Plane", &ctx->stats.prach_cplane_hist, ctx->T2a_max_cp_sym_diff, ctx->T2a_min_cp_sym_diff);
}

void get_packet_processor_stats(void *context, oru_packet_processor_stats_t *out_stats)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  if (ctx && out_stats) {
    *out_stats = ctx->stats;
    out_stats->dl_tdd_mismatch += ctx->thread_safe_stats.dl_tdd_mismatch;
    out_stats->ul_tdd_mismatch += ctx->thread_safe_stats.ul_tdd_mismatch;
    out_stats->ul_cplane_missing += ctx->thread_safe_stats.ul_cplane_missing;
    out_stats->prach_cplane_missing += ctx->thread_safe_stats.prach_cplane_missing;
    out_stats->prach_cplane_missing_ant += ctx->thread_safe_stats.prach_cplane_missing_ant;
    out_stats->prach_cplane_missing_inactive += ctx->thread_safe_stats.prach_cplane_missing_inactive;
    out_stats->prach_cplane_missing_stale += ctx->thread_safe_stats.prach_cplane_missing_stale;
    out_stats->prach_cplane_missing_early += ctx->thread_safe_stats.prach_cplane_missing_early;
    out_stats->prach_out_of_mbufs += ctx->thread_safe_stats.prach_out_of_mbufs;
    out_stats->prach_jobs_pool_exhausted += ctx->thread_safe_stats.prach_jobs_pool_exhausted;
    out_stats->prach_sections_unserved = ctx->thread_safe_stats.prach_sections_unserved;
    out_stats->out_of_mbufs += ctx->thread_safe_stats.out_of_mbufs;
    out_stats->total_uplane_sent = ctx->thread_safe_stats.total_uplane_sent;
    out_stats->uplane_tx_dropped = ctx->thread_safe_stats.uplane_tx_dropped;
    out_stats->ul_uplane_ota_delay_sum += ctx->thread_safe_stats.ul_uplane_ota_delay_sum;
    out_stats->ul_uplane_ota_delay_count += ctx->thread_safe_stats.ul_uplane_ota_delay_count;
    out_stats->bfw_stale = ctx->thread_safe_stats.bfw_stale;
  }
}

int read_dl_iq_streams(void *context,
                       dl_iq_stream_t *streams,
                       uint32_t *iq_arena,
                       int max_streams,
                       uint64_t *hyper_frame,
                       int *frame,
                       int *slot,
                       int *symbol)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  if (ctx == NULL)
    return -1;
  dl_symbol_job_t *job;
  int ret = -1;
  while (ret != 0) {
    ret = rte_ring_dequeue(ctx->dl_ready_jobs, (void **)&job);
    rte_pause();
  }

  fh_split_absolute_symbol(ctx->numerology, job->absolute_symbol, hyper_frame, frame, slot, symbol);

  // Each fragment becomes one output stream, packed back to back in iq_arena (start_prb/num_prb are
  // metadata, not an offset into a full-band buffer). add_dl_fragment() kept the total within
  // DL_IQ_ARENA_PRBS(), so the arena cannot overflow.
  int out_count = 0;
  size_t arena_off = 0;
  for (int f = 0; f < job->num_fragments; f++) {
    dl_fragment_t *frag = &job->fragments[f];
    if (out_count >= max_streams) {
      // Caller-sized array too small for what this symbol actually carried - drop the rest rather
      // than overflow. Sizing streams/iq_arena for MAX_DL_FRAGMENTS_PER_SYMBOL avoids this.
      LOG_W(HW, "ORU: read_dl_iq_streams() output too small (max_streams=%d) - dropping remaining fragments\n", max_streams);
      if (frag->mbuf) {
        rte_pktmbuf_free(frag->mbuf);
      }
      continue;
    }
    dl_iq_stream_t *out = &streams[out_count];
    out->ant_id = frag->eaxc_id;
    out->beam_id = frag->beam_id;
    out->start_prb = frag->start_prbc;
    out->num_prb = frag->num_prbc;
    out->bfw = frag->bfw;
    out->iq = iq_arena + arena_off;
    arena_off += (size_t)frag->num_prbc * NR_NB_SC_PER_RB;
    fh_unpack_prbs(frag->comp_method, frag->iq_width, 0, frag->num_prbc, frag->iq_data, out->iq);
    if (frag->mbuf) {
      rte_pktmbuf_free(frag->mbuf);
    }
    out_count++;
  }

  ret = rte_ring_enqueue(ctx->dl_free_jobs, (void *)job);
  AssertFatal(ret == 0,
              "Failed to enqueue to ring dl_free_jobs. dl_free_jobs num_elements %d\n",
              rte_ring_count(ctx->dl_free_jobs));
  return out_count;
}

// Absolute symbol of symbol `symbol` of slot_in_frame, the occurrence nearest to now
static uint64_t prach_target_symbol(const oru_packet_processor_context_t *ctx, int slot_in_frame, int symbol)
{
  int num_symbols_per_frame = fh_symbols_per_frame(ctx->numerology);
  uint32_t current_symbol_in_frame = ctx->current_absolute_symbol % num_symbols_per_frame;
  int symbol_in_frame = NR_SYMBOLS_PER_SLOT * slot_in_frame + symbol;
  int32_t diff = symbol_in_frame - current_symbol_in_frame;
  if (diff < -num_symbols_per_frame / 2) {
    diff += num_symbols_per_frame;
  } else if (diff > num_symbols_per_frame / 2) {
    diff -= num_symbols_per_frame;
  }
  return ctx->current_absolute_symbol + diff;
}

int get_prach_beam_id(void *context, int slot_in_frame, int aarx, int symbol)
{
  oru_bfw_set_t bfw;
  return get_prach_bfw_set(context, slot_in_frame, aarx, symbol, &bfw);
}

int get_prach_bfw_set(void *context, int slot_in_frame, int aarx, int symbol, oru_bfw_set_t *bfw)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  *bfw = (oru_bfw_set_t){0};
  if (ctx == NULL || slot_in_frame < 0 || slot_in_frame >= FH_MAX_SLOTS_PER_FRAME || aarx < 0 || aarx >= MAX_ANTENNAS)
    return -1;
  const uint64_t target_absolute_symbol = prach_target_symbol(ctx, slot_in_frame, symbol);
  const prach_job_t *job = find_prach_job(ctx, slot_in_frame, aarx, target_absolute_symbol);
  if (job == NULL || target_absolute_symbol < job->start_absolute_symbol
      || target_absolute_symbol >= job->start_absolute_symbol + job->num_symbols)
    return -1;
  *bfw = job->bfw;
  return job->beam_id;
}

int get_bf_weights(void *context, const oru_bfw_set_t *set, int bundle, uint16_t *beam_id, c16_t *weights)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  DevAssert(bundle >= 0 && bundle < set->num_bundles);
  uint32_t pos = set->first + bundle;
  oru_bfw_ref_t ref = *bfw_ring_entry(ctx, pos);
  atomic_thread_fence(memory_order_acquire);
  // The entry was overwritten once the ring moved a full turn past it
  if (atomic_load_explicit(&ctx->bfw_ring_reserve, memory_order_relaxed) - pos > ORU_BFW_RING_SIZE)
    goto stale;
  if (ref.gen == 0) {
    *beam_id = ref.beam_id;
    return 0;
  }
  oru_bfw_slot_t *s = &ctx->bfw_slots[ref.slot];
  if (atomic_load_explicit(&s->gen, memory_order_acquire) != ref.gen)
    goto stale;
  int n = s->n;
  memcpy(weights, s->w, n * sizeof(*weights));
  atomic_thread_fence(memory_order_acquire);
  if (atomic_load_explicit(&s->gen, memory_order_relaxed) != ref.gen)
    goto stale;
  *beam_id = ref.beam_id;
  return n;
stale:
  atomic_fetch_add_explicit(&ctx->thread_safe_stats.bfw_stale, 1, memory_order_relaxed);
  return -1;
}

int get_ready_job_count(void *context)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  if (ctx == NULL)
    return 0;
  return rte_ring_count(ctx->dl_ready_jobs);
}



int poll_ul_job(void *context, ul_job_t *job)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  if (ctx == NULL || job == NULL) {
    return -1;
  }
  ul_job_t *dequeued_job = NULL;
  if (rte_ring_dequeue(ctx->ul_ready_jobs, (void **)&dequeued_job) == 0) {
    *job = *dequeued_job;
    rte_ring_enqueue(ctx->ul_free_jobs, (void *)dequeued_job);
    return 0;
  }
  return -1;
}

// Send a batch of U-plane packets. The eCPRI sequence numbers are assigned here, per eAxC, under the
// lock that also covers the send: several workers build packets and reach the transmitter out of build
// order (O-RAN CUS 3.1.3.1.7).
static void send_uplane(oru_packet_processor_context_t *ctx, struct rte_mbuf **mbufs, uint32_t num_mbufs)
{
  rte_spinlock_lock(&ctx->ul_send_lock);
  for (uint32_t i = 0; i < num_mbufs; i++) {
    struct xran_ecpri_hdr *ecpri_header = rte_pktmbuf_mtod(mbufs[i], struct xran_ecpri_hdr *);
    const uint16_t eaxc = rte_be_to_cpu_16(ecpri_header->ecpri_xtc_id);
    ecpri_header->ecpri_seq_id.bits.seq_id = ctx->ul_seq_id[eaxc]++;
  }
  int sent = ctx->send_func(ctx->io_controller, mbufs, num_mbufs);
  rte_spinlock_unlock(&ctx->ul_send_lock);
  ctx->thread_safe_stats.total_uplane_sent += sent;
  ctx->thread_safe_stats.uplane_tx_dropped += num_mbufs - sent;
}

void write_ul_iq(void *context, uint32_t *rxdataF, int symbol, const ul_job_t *job)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  if (ctx == NULL || job == NULL)
    return;
  AssertFatal(symbol >= job->symbol && symbol < job->symbol + job->num_symbols && symbol < NR_SYMBOLS_PER_SLOT,
              "Symbol %d outside of job range [%d, %d)\n",
              symbol,
              job->symbol,
              job->symbol + job->num_symbols);

  // Delay from OTA symbol to packet send: current timer symbol minus the absolute symbol of this UL symbol.
  const uint64_t ota_absolute_symbol = fh_absolute_symbol(ctx->numerology, job->hyper_frame, job->frame, job->slot_in_frame, symbol);
  int64_t delay = (int64_t)ctx->current_absolute_symbol - (int64_t)ota_absolute_symbol;
  atomic_fetch_add_explicit(&ctx->thread_safe_stats.ul_uplane_ota_delay_sum, delay, memory_order_relaxed);
  atomic_fetch_add_explicit(&ctx->thread_safe_stats.ul_uplane_ota_delay_count, 1, memory_order_relaxed);

  const bool use_comp = (job->response_payload.comp_method != 0);
  const size_t comp_hdr_len = ul_comp_hdr_len(ctx, job->response_payload.comp_method);

  int section_id = job->response_payload.section_id;
  int total_ul_rbs = job->num_prb;
  int start_prb_base = job->start_prb;
  int frame = job->frame & 0xff;
  int slot_in_frame = job->slot_in_frame;
  int mu = ctx->numerology;

  struct rte_mbuf *mbufs[MAX_MBUFS_PER_SYMBOL];
  uint32_t num_mbufs = 0;

  int rbs_sent = 0;
  const size_t overhead = sizeof(struct rte_ether_hdr) + sizeof(struct xran_ecpri_hdr) + sizeof(struct radio_app_common_hdr)
                          + sizeof(struct data_section_hdr) + comp_hdr_len;
  const size_t prb_bytes = use_comp ? (size_t)FH_COMP_PRB_BYTES(job->response_payload.iq_width)
                                    : (size_t)(NR_NB_SC_PER_RB * sizeof(int32_t));
  int max_prb_per_packet = (int)((ctx->mtu - overhead) / prb_bytes);

  while (rbs_sent < total_ul_rbs) {
    int num_ul_rbs = total_ul_rbs - rbs_sent;
    if (num_ul_rbs > max_prb_per_packet) {
      num_ul_rbs = max_prb_per_packet;
    }

    struct rte_mbuf *pkt = ctx->alloc_func(ctx->io_controller);
    if (pkt == NULL) {
      ctx->thread_safe_stats.out_of_mbufs++;
      break;
    }

    const size_t header_length =
        sizeof(struct xran_ecpri_hdr) + sizeof(struct radio_app_common_hdr) + sizeof(struct data_section_hdr) + comp_hdr_len;
    const uint num_sc = num_ul_rbs * NR_NB_SC_PER_RB;
    size_t data_len = use_comp ? (size_t)FH_COMP_PRB_BYTES(job->response_payload.iq_width) * num_ul_rbs
                               : (size_t)sizeof(int32_t) * num_sc;

    char *buf = rte_pktmbuf_append(pkt, (uint16_t)(header_length + data_len));
    if (buf == NULL) {
      LOG_W(HW, "ORU: Failed to append data to mbuf (insufficient space)\n");
      rte_pktmbuf_free(pkt);
      break;
    }

    if (num_mbufs == (MAX_MBUFS_PER_SYMBOL - 1)) {
      send_uplane(ctx, mbufs, num_mbufs);
      num_mbufs = 0;
    }
    mbufs[num_mbufs++] = pkt;

    struct xran_ecpri_hdr *ecpri_header = (struct xran_ecpri_hdr *)buf;
    uint16_t ecpri_payload_size = (uint16_t)(header_length - 4 + data_len);
    fill_ecpri_header(ecpri_header, ECPRI_IQ_DATA, ecpri_payload_size, job->eaxc, 0 /* see send_uplane() */);

    struct radio_app_common_hdr *radio_app_header = (struct radio_app_common_hdr *)(ecpri_header + 1);
    fill_radio_app_header(radio_app_header, 0, XRAN_DIR_UL, frame, slot_in_frame, symbol, mu);

    struct data_section_hdr *data_section_header = (struct data_section_hdr *)(radio_app_header + 1);
    fill_data_section_header(data_section_header, num_ul_rbs, start_prb_base + rbs_sent, section_id);

    uint8_t *iq_data_start = put_ul_comp_hdr(ctx,
                                             (uint8_t *)(data_section_header + 1),
                                             job->response_payload.comp_method,
                                             job->response_payload.iq_width);

    const int16_t *src = (const int16_t *)&rxdataF[(start_prb_base + rbs_sent) * NR_NB_SC_PER_RB];
    if (use_comp) {
      fh_compress_prbs((fh_comp_method_t)job->response_payload.comp_method,
                       job->response_payload.iq_width,
                       num_ul_rbs,
                       src,
                       (int8_t *)iq_data_start);
    } else {
      byteswap16_be(src, iq_data_start, num_sc * 2);
    }
    rbs_sent += num_ul_rbs;
  }

  if (num_mbufs > 0)
    send_uplane(ctx, mbufs, num_mbufs);
}

void write_prach_iq(void *context, uint32_t **txdataF, int nb_rx, int frame, int slot_in_frame, int symbol)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  if (ctx == NULL)
    return;

  uint64_t target_absolute_symbol = prach_target_symbol(ctx, slot_in_frame, symbol);
  struct rte_mbuf *mbufs[MAX_MBUFS_PER_SYMBOL];
  uint32_t num_mbufs = 0;

  for (int aarx = 0; aarx < nb_rx; aarx++) {
    if (slot_in_frame < 0 || slot_in_frame >= FH_MAX_SLOTS_PER_FRAME) {
      RATELIMIT(PRACH_ERR_LOG_RATELIMIT, { LOG_W(HW, "PRACH UP: Invalid slot_in_frame %d\n", slot_in_frame); });
      continue;
    }
    prach_job_t *job = find_prach_job(ctx, slot_in_frame, aarx, target_absolute_symbol);
    if (job == NULL || target_absolute_symbol < job->start_absolute_symbol
        || target_absolute_symbol >= job->start_absolute_symbol + job->num_symbols) {
      ctx->thread_safe_stats.prach_cplane_missing++;
      if (job == NULL) {
        ctx->thread_safe_stats.prach_cplane_missing_inactive++;
        RATELIMIT(PRACH_ERR_LOG_RATELIMIT,
                  { LOG_W(HW, "PRACH UP: Missing C-Plane - Inactive job for slot %d, aarx %d\n", slot_in_frame, aarx); });
      } else if (target_absolute_symbol < job->start_absolute_symbol) {
        ctx->thread_safe_stats.prach_cplane_missing_early++;
        RATELIMIT(PRACH_ERR_LOG_RATELIMIT, {
          LOG_W(HW,
                "PRACH UP: Missing C-Plane - Early symbol %lu (job start %lu) for slot %d, aarx %d\n",
                target_absolute_symbol,
                job->start_absolute_symbol,
                slot_in_frame,
                aarx);
        });
      } else {
        ctx->thread_safe_stats.prach_cplane_missing_stale++;
        RATELIMIT(PRACH_ERR_LOG_RATELIMIT, {
          LOG_W(HW,
                "PRACH UP: Missing C-Plane - Stale symbol %lu (job end %lu) for slot %d, aarx %d\n",
                target_absolute_symbol,
                job->start_absolute_symbol + job->num_symbols,
                slot_in_frame,
                aarx);
        });
      }
      continue;
    }

    int section_id = job->section_id;
    int num_ul_rbs = job->num_prb;
    int start_prb = job->start_prb;
    int filter_id = job->filter_id;

    struct rte_mbuf *pkt = ctx->alloc_func(ctx->io_controller);
    if (pkt == NULL) {
      ctx->thread_safe_stats.prach_out_of_mbufs++;
      ctx->thread_safe_stats.out_of_mbufs++;
      RATELIMIT(PRACH_ERR_LOG_RATELIMIT, { LOG_W(HW, "PRACH UP: Failed to allocate mbuf\n"); });
      continue;
    }

    const bool prach_compressed = job->comp_method != FH_COMP_NONE;
    const size_t header_length = sizeof(struct xran_ecpri_hdr) + sizeof(struct radio_app_common_hdr)
                                 + sizeof(struct data_section_hdr) + ul_comp_hdr_len(ctx, job->comp_method);
    const uint prach_length = 139;
    // O-RAN CUS, 8.3.2: uncompressed U-plane sections carry all 12 complex REs of each advertised PRB.
    size_t data_len = prach_compressed ? (size_t)FH_COMP_PRB_BYTES(job->iq_width) * FH_PRACH_NUM_PRBS
                                       : (size_t)num_ul_rbs * NR_NB_SC_PER_RB * sizeof(c16_t);
    if (!prach_compressed && data_len < (ctx->prach_kbar + prach_length * 2) * sizeof(uint16_t)) {
      rte_pktmbuf_free(pkt);
      continue;
    }

    char *buf = rte_pktmbuf_append(pkt, (uint16_t)(header_length + data_len));
    if (buf == NULL) {
      ctx->thread_safe_stats.prach_out_of_mbufs++;
      ctx->thread_safe_stats.out_of_mbufs++;
      rte_pktmbuf_free(pkt);
      RATELIMIT(PRACH_ERR_LOG_RATELIMIT, { LOG_W(HW, "PRACH UP: Failed to append data to mbuf\n"); });
      continue;
    }

    mbufs[num_mbufs++] = pkt;
    job->served = true;

    struct xran_ecpri_hdr *ecpri_header = (struct xran_ecpri_hdr *)buf;
    uint16_t ecpri_payload_size = (uint16_t)(header_length - 4 + data_len);

    fill_ecpri_header(ecpri_header, ECPRI_IQ_DATA, ecpri_payload_size, job->eaxc, 0 /* see send_uplane() */);

    struct radio_app_common_hdr *radio_app_header = (struct radio_app_common_hdr *)(ecpri_header + 1);
    fill_radio_app_header(radio_app_header, filter_id, XRAN_DIR_UL, frame & 0xff, slot_in_frame, symbol, ctx->numerology);

    struct data_section_hdr *data_section_header = (struct data_section_hdr *)(radio_app_header + 1);
    fill_data_section_header(data_section_header, num_ul_rbs, start_prb, section_id);

    uint8_t *iq_data_start = put_ul_comp_hdr(ctx, (uint8_t *)(data_section_header + 1), job->comp_method, job->iq_width);
    if (prach_compressed) {
      fh_compress_prach(job->comp_method, job->iq_width, ctx->prach_kbar, (const int16_t *)txdataF[aarx], (int8_t *)iq_data_start);
    } else {
      uint16_t *dst = (uint16_t *)iq_data_start;
      memset(dst, 0, data_len);
      byteswap16_be(txdataF[aarx], dst + ctx->prach_kbar, prach_length * 2);
    }
  }

  if (num_mbufs > 0)
    send_uplane(ctx, mbufs, num_mbufs);
}

void test_get_dl_cplane_info(void *context, uint64_t target_absolute_symbol, int ant_id, bool *cplane_received, int *section_id, int *expected_iq)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  if (!ctx) return;
  uint32_t job_index = target_absolute_symbol % NUM_CONCURRENT_DL_SYMBOL_WINDOWS;
  dl_symbol_job_t *job = ctx->dl_symbol_rx_window[job_index];
  dl_stream_slot_t *stream = NULL;
  if (job && job->absolute_symbol == target_absolute_symbol) {
    for (int s = 0; s < job->num_streams && !stream; s++)
      if (job->streams[s].eaxc_id == ant_id && job->streams[s].num_section_ids > 0)
        stream = &job->streams[s];
  }
  if (cplane_received) *cplane_received = stream != NULL;
  if (stream) {
    if (section_id) *section_id = stream->section_ids[0];
    if (expected_iq) *expected_iq = stream->expected_iq;
  }
}

void test_get_prach_cplane_info(void *context, int slot, uint16_t eaxc, bool *active, int *section_id, int *num_prb)
{
  oru_packet_processor_context_t *ctx = (oru_packet_processor_context_t *)context;
  if (!ctx) return;
  if (slot < 0 || slot >= FH_MAX_SLOTS_PER_FRAME) return;
  int aarx = oru_eaxc_index(&ctx->eaxc_map, ORU_EAXC_PRACH, eaxc);
  if (aarx < 0 || aarx >= MAX_ANTENNAS) return;
  // the first job of the slot that the reader holds: the test thread is the PRACH reader
  take_prach_jobs(ctx);
  const prach_rx_entry_t *entry = &ctx->prach_rx[slot % PRACH_SLOT_DEPTH][aarx];
  if (active)
    *active = entry->num > 0;
  if (entry->num == 0)
    return;
  if (section_id)
    *section_id = entry->jobs[0]->section_id;
  if (num_prb)
    *num_prb = entry->jobs[0]->num_prb;
}
