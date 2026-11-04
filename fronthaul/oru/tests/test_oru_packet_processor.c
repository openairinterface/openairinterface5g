/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include <stdio.h>
#include <stdint.h>
#include <assert.h>
#include <string.h>
#include <unistd.h>
#include <rte_common.h>
#include <rte_eal.h>
#include <rte_mbuf.h>
#include <rte_ether.h>
#include <rte_byteorder.h>
#include "xran_pkt_api.h"
#include "xran_pkt_up.h"
#include "oru_packet_processor.h"
#include "fh_compression.h"

#include "log.h"
#include "common/config/config_userapi.h"

// The RU port eAxC layout, as nr-oru builds it without eAxC lists. init_packet_processor() copies it.
static const oru_eaxc_lists_t *ru_ports(int prach_eaxc_offset)
{
  static oru_eaxc_lists_t lists;
  lists = oru_eaxc_ru_port_lists(prach_eaxc_offset);
  return &lists;
}

configmodule_interface_t *uniqCfg = NULL;

/* Global config for tests, matches processor init */
struct xran_eaxcid_config g_eaxcid_config = {.mask_cuPortId = 0xF000,
                                             .mask_bandSectorId = 0x0F00,
                                             .mask_ccId = 0x00F0,
                                             .mask_ruPortId = 0x000F,
                                             .bit_cuPortId = 12,
                                             .bit_bandSectorId = 8,
                                             .bit_ccId = 4,
                                             .bit_ruPortId = 0};

struct rte_mempool *mp = NULL;

#define TEST_PRACH_KBAR 4

static int16_t g_ul_known_src[20 * FH_VALS_PER_PRB];
static int16_t g_ul_recovered_iq[20 * FH_VALS_PER_PRB];
static const int g_ul_test_num_prb = 20;
static const int g_ul_test_iq_width = 9;

void setup_dpdk(int argc, char **argv)
{
  int ret = rte_eal_init(argc, argv);
  assert(ret >= 0);
  logInit();
  mp = rte_pktmbuf_pool_create("test_pool", 1024, 0, 0, 10000, rte_socket_id());
  assert(mp != NULL);
}

void *test_alloc_mbuf(void *io_controller)
{
  return rte_pktmbuf_alloc(mp);
}

void *last_sent_mbuf = NULL;
size_t last_sent_size = 0;

int test_send_mbuf(void *io_controller, struct rte_mbuf **mbufs, uint32_t num_mbufs)
{
  for (uint32_t i = 0; i < num_mbufs; i++) {
    if (last_sent_mbuf) {
      rte_pktmbuf_free(last_sent_mbuf);
    }
    last_sent_mbuf = mbufs[i];
    last_sent_size = rte_pktmbuf_pkt_len(mbufs[i]) + 14;
  }
  return num_mbufs;
}

// Places/sums read_dl_iq_streams()'s raw output into txdataF, and picks a representative
// beam_id per antenna (largest PRB coverage) for tests that check it.
static void test_assemble_streams(uint32_t **txdataF,
                                  int nb_tx,
                                  int num_prb,
                                  const dl_iq_stream_t *streams,
                                  int num_streams,
                                  uint16_t *beam_ids)
{
  for (int a = 0; a < nb_tx; a++) {
    memset(txdataF[a], 0, num_prb * 12 * sizeof(uint32_t));
  }
  int best_num_prb[nb_tx];
  memset(best_num_prb, 0, sizeof(best_num_prb));
  if (beam_ids) {
    memset(beam_ids, 0, nb_tx * sizeof(*beam_ids));
  }
  for (int i = 0; i < num_streams; i++) {
    const dl_iq_stream_t *s = &streams[i];
    if (s->ant_id >= (unsigned)nb_tx) {
      continue;
    }
    int16_t *dst = (int16_t *)&txdataF[s->ant_id][s->start_prb * 12];
    const int16_t *src = (const int16_t *)s->iq;
    for (int j = 0; j < s->num_prb * 12 * 2; j++) {
      dst[j] += src[j];
    }
    if (beam_ids && s->num_prb > best_num_prb[s->ant_id]) {
      best_num_prb[s->ant_id] = s->num_prb;
      beam_ids[s->ant_id] = s->beam_id;
    }
  }
}

void test_init_cleanup()
{
  printf("Testing init and cleanup...\n");
  void *ctx = init_packet_processor(1,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);
  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.dl_tdd_mismatch == 0);
  assert(stats.ul_tdd_mismatch == 0);
  cleanup_packet_processor(ctx);
  printf("Init/cleanup passed!\n");
}

void test_cplane_timing_errors()
{
  printf("Testing C-Plane timing errors...\n");
  void *ctx = init_packet_processor(1,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  // Set current symbol
  uint64_t current_sym = 1000;
  handle_absolute_symbol_tick(ctx, current_sym);

  struct rte_mbuf *mbuf = rte_pktmbuf_alloc(mp);
  assert(mbuf != NULL);

  // Create eCPRI header
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);
  ecpri->ecpri_seq_id.bits.seq_id = 1;

  // Create App Header (early packet)
  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(mbuf, sizeof(struct xran_cp_radioapp_section1_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_DL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
  // Let's target a symbol in the future that is early
  int num_symbols_per_frame = 10 * (1 << 1) * 14;
  uint64_t target_sym = current_sym + 50; // Early
  apphdr->cmnhdr.field.frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  apphdr->cmnhdr.field.subframeId = slot_in_frame / (1 << 1);
  apphdr->cmnhdr.field.slotId = slot_in_frame % (1 << 1);
  apphdr->cmnhdr.field.startSymbolId = target_sym % 14;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

  struct xran_cp_radioapp_section1 *sec =
      (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(mbuf, sizeof(struct xran_cp_radioapp_section1));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s1.numSymbol = 1;
  sec->hdr.u1.common.numPrbc = 0;
  // Need to handle endianness for section
  xran_swap_be64_inplace(sec);

  // Send early packet
  handle_cplane_packet(ctx, mbuf);

  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_early == 1);
  assert(stats.dl_tdd_mismatch == 0);
  assert(stats.ul_tdd_mismatch == 0);

  cleanup_packet_processor(ctx);
  printf("C-Plane timing errors passed!\n");
}

void test_cplane_uplane_match()
{
  printf("Testing C-Plane / U-Plane match...\n");
  int mu = 1; // 30kHz
  int slots_per_subframe = 1 << mu;
  // T2a_cp ranges: 200 to 400 us (approx 5 to 11 symbols)
  // T2a_up ranges: 100 to 300 us (approx 2 to 8 symbols)
  void *ctx = init_packet_processor(mu,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  uint64_t current_sym = 1000;
  handle_absolute_symbol_tick(ctx, current_sym);

  uint64_t target_sym = current_sym + 7; // Good for C-plane (between 5 and 11)

  // 1. C-plane packet
  struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0); // Ant 0

  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_DL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;

  int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  apphdr->cmnhdr.field.frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  apphdr->cmnhdr.field.subframeId = slot_in_frame / slots_per_subframe;
  apphdr->cmnhdr.field.slotId = slot_in_frame % slots_per_subframe;
  apphdr->cmnhdr.field.startSymbolId = target_sym % 14;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

  struct xran_cp_radioapp_section1 *sec =
      (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s1.numSymbol = 1;
  sec->hdr.u.s1.beamId = 37;
  sec->hdr.u1.common.numPrbc = 1;
  xran_swap_be64_inplace(sec);

  handle_cplane_packet(ctx, c_mbuf);

  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_early == 0);
  assert(stats.cplane_err_late == 0);
  assert(stats.total_cplane == 1);
  assert(stats.dl_tdd_mismatch == 0);
  assert(stats.ul_tdd_mismatch == 0);

  // Advance time so U-plane is in valid range (target_sym = current_sym + 4 -> 4 is between 2 and 8)
  current_sym += 3;
  handle_absolute_symbol_tick(ctx, current_sym);

  // 2. U-plane packet
  struct rte_mbuf *u_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *u_ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct xran_ecpri_hdr));
  u_ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0); // Ant 0

  struct radio_app_common_hdr *u_app =
      (struct radio_app_common_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct radio_app_common_hdr));
  u_app->frame_id = (target_sym / num_symbols_per_frame) % 256;
  u_app->sf_slot_sym.subframe_id = slot_in_frame / slots_per_subframe;
  u_app->sf_slot_sym.slot_id = slot_in_frame % slots_per_subframe;
  u_app->sf_slot_sym.symb_id = target_sym % 14;
  u_app->sf_slot_sym.value = rte_cpu_to_be_16(u_app->sf_slot_sym.value);

  struct data_section_hdr *u_data = (struct data_section_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct data_section_hdr));
  u_data->fields.num_prbu = 1; // 1 PRB for testing
  u_data->fields.start_prbu = 0;
  u_data->fields.sect_id = 0;
  u_data->fields.all_bits = rte_cpu_to_be_32(u_data->fields.all_bits);

  // IQ Data
  uint16_t *iq = (uint16_t *)rte_pktmbuf_append(u_mbuf, 1 * 12 * 4); // 1 PRB * 12 SC * 4 bytes
  assert(iq != NULL);
  iq[0] = 0xFF00;
  iq[1] = 0xEE11;
  iq[2] = 0xDD22;
  iq[3] = 0xCC33;

  handle_uplane_packet(ctx, u_mbuf);

  get_packet_processor_stats(ctx, &stats);
  assert(stats.uplane_err_early == 0);
  assert(stats.uplane_err_late == 0);
  assert(stats.dl_tdd_mismatch == 0);
  assert(stats.ul_tdd_mismatch == 0);

  // 3. Advance to trigger window expiry and job completion
  current_sym += 10;
  handle_absolute_symbol_tick(ctx, current_sym);

  uint32_t *txdataF[4] = {0};
  uint32_t output_iq[273 * 12] = {0};
  txdataF[0] = output_iq;

  int frame, slot, symbol;
  uint64_t hyper_frame;
  uint16_t beam_ids[1] = {0};
  dl_iq_stream_t dl_streams[MAX_DL_FRAGMENTS_PER_SYMBOL];
  uint32_t dl_iq_arena[DL_IQ_ARENA_PRBS(273) * 12];
  do {
    int n = read_dl_iq_streams(ctx, dl_streams, dl_iq_arena, MAX_DL_FRAGMENTS_PER_SYMBOL, &hyper_frame, &frame, &slot, &symbol);
    test_assemble_streams(txdataF, 1, 273, dl_streams, n, beam_ids);
  } while (!(frame == (target_sym / num_symbols_per_frame) % 1024 && slot == slot_in_frame && symbol == target_sym % 14));

  assert(symbol == target_sym % 14);
  assert(beam_ids[0] == 37);
  uint16_t *out_iq = (uint16_t *)output_iq;
  assert(out_iq[0] == 0x00FF);
  assert(out_iq[1] == 0x11EE);
  assert(out_iq[2] == 0x22DD);
  assert(out_iq[3] == 0x33CC);

  cleanup_packet_processor(ctx);
  printf("C-Plane / U-Plane match passed!\n");
}

// start_prbu/num_prbu are wire-controlled. combine_dl_streams() later writes num_prb PRBs at
// start_prb into a txDataF buffer sized for ctx->num_prb PRBs - a packet claiming a range beyond
// ctx->num_prb must be rejected up front, not handed through to that write.
void test_uplane_prb_range_rejected()
{
  printf("Testing U-Plane PRB range rejection...\n");
  int mu = 1;
  void *ctx = init_packet_processor(mu,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  uint64_t current_sym = 1000;
  handle_absolute_symbol_tick(ctx, current_sym);

  struct rte_mbuf *u_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *u_ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct xran_ecpri_hdr));
  u_ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0); // Ant 0

  struct radio_app_common_hdr *u_app =
      (struct radio_app_common_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct radio_app_common_hdr));
  u_app->frame_id = 0;
  u_app->sf_slot_sym.symb_id = 0;
  u_app->sf_slot_sym.value = rte_cpu_to_be_16(u_app->sf_slot_sym.value);

  struct data_section_hdr *u_data = (struct data_section_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct data_section_hdr));
  u_data->fields.num_prbu = 10; // 270 + 10 = 280 > ctx->num_prb (273)
  u_data->fields.start_prbu = 270;
  u_data->fields.sect_id = 0;
  u_data->fields.all_bits = rte_cpu_to_be_32(u_data->fields.all_bits);

  uint16_t *iq = (uint16_t *)rte_pktmbuf_append(u_mbuf, 10 * 12 * 4);
  assert(iq != NULL);
  memset(iq, 0, 10 * 12 * 4);

  handle_uplane_packet(ctx, u_mbuf);

  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.uplane_err_prb_range == 1);
  assert(stats.uplane_missing_cplane == 0); // rejected before the C-Plane stream lookup even ran
  assert(stats.uplane_err_short_payload == 0);

  cleanup_packet_processor(ctx);
  printf("U-Plane PRB range rejection passed!\n");
}

// xran_extract_iq_samples() returns the packet length still remaining after stripping headers -
// a truncated packet (fewer bytes than num_prbu/iqWidth/compMeth implies) must be rejected before
// its iq_data pointer is handed off to the deferred unpack_iq() in read_dl_iq_streams().
void test_uplane_short_payload_rejected()
{
  printf("Testing U-Plane short payload rejection...\n");
  int mu = 1;
  void *ctx = init_packet_processor(mu,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  uint64_t current_sym = 1000;
  handle_absolute_symbol_tick(ctx, current_sym);

  struct rte_mbuf *u_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *u_ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct xran_ecpri_hdr));
  u_ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0); // Ant 0

  struct radio_app_common_hdr *u_app =
      (struct radio_app_common_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct radio_app_common_hdr));
  u_app->frame_id = 0;
  u_app->sf_slot_sym.symb_id = 0;
  u_app->sf_slot_sym.value = rte_cpu_to_be_16(u_app->sf_slot_sym.value);

  struct data_section_hdr *u_data = (struct data_section_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct data_section_hdr));
  u_data->fields.num_prbu = 1; // uncompressed 1 PRB needs 12 * 2 * sizeof(uint16_t) = 48 bytes
  u_data->fields.start_prbu = 0;
  u_data->fields.sect_id = 0;
  u_data->fields.all_bits = rte_cpu_to_be_32(u_data->fields.all_bits);

  // Only 8 of the required 48 bytes present - truncated packet.
  uint16_t *iq = (uint16_t *)rte_pktmbuf_append(u_mbuf, 8);
  assert(iq != NULL);
  memset(iq, 0, 8);

  handle_uplane_packet(ctx, u_mbuf);

  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.uplane_err_short_payload == 1);
  assert(stats.uplane_err_prb_range == 0);
  assert(stats.uplane_missing_cplane == 0);

  cleanup_packet_processor(ctx);
  printf("U-Plane short payload rejection passed!\n");
}

// Two C-Plane sections for one beam (disjoint PRB ranges) must merge into one stream. A repeated
// section_id is rejected as a duplicate. A third section with a *different* beam on the same eaxc
// (sub-band precoding) is accepted as a genuinely separate stream, not merged or rejected.
void test_dl_multi_section_same_beam()
{
  printf("Testing DL multi-section same-beam merge...\n");
  int mu = 1; // 30kHz
  int slots_per_subframe = 1 << mu;
  void *ctx = init_packet_processor(mu,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  uint64_t current_sym = 1000;
  handle_absolute_symbol_tick(ctx, current_sym);

  uint64_t target_sym = current_sym + 7;
  int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  int frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  int subframeId = slot_in_frame / slots_per_subframe;
  int slotId = slot_in_frame % slots_per_subframe;
  int startSymbolId = target_sym % 14;
  const uint16_t beam_id = 42;

  // Two C-Plane sections for the same eaxc/beam, disjoint PRB ranges, distinct sectionId.
  int section_ids[2] = {0, 1};
  int start_prbc[2] = {0, 10};
  int num_prbc[2] = {10, 10};
  for (int i = 0; i < 2; i++) {
    struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
    struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
    ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);

    struct xran_cp_radioapp_section1_header *apphdr =
        (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1_header));
    memset(apphdr, 0, sizeof(*apphdr));
    apphdr->cmnhdr.field.dataDirection = XRAN_DIR_DL;
    apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
    apphdr->cmnhdr.field.frameId = frameId;
    apphdr->cmnhdr.field.subframeId = subframeId;
    apphdr->cmnhdr.field.slotId = slotId;
    apphdr->cmnhdr.field.startSymbolId = startSymbolId;
    apphdr->cmnhdr.numOfSections = 1;
    apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
    apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

    struct xran_cp_radioapp_section1 *sec =
        (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1));
    memset(sec, 0, sizeof(*sec));
    sec->hdr.u.s1.numSymbol = 1;
    sec->hdr.u.s1.beamId = beam_id;
    sec->hdr.u1.common.sectionId = section_ids[i];
    sec->hdr.u1.common.startPrbc = start_prbc[i];
    sec->hdr.u1.common.numPrbc = num_prbc[i];
    xran_swap_be64_inplace(sec);
    handle_cplane_packet(ctx, c_mbuf);
  }

  // Re-declaring sectionId 0 must be rejected as a duplicate, not merged as a third section.
  {
    struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
    struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
    ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);

    struct xran_cp_radioapp_section1_header *apphdr =
        (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1_header));
    memset(apphdr, 0, sizeof(*apphdr));
    apphdr->cmnhdr.field.dataDirection = XRAN_DIR_DL;
    apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
    apphdr->cmnhdr.field.frameId = frameId;
    apphdr->cmnhdr.field.subframeId = subframeId;
    apphdr->cmnhdr.field.slotId = slotId;
    apphdr->cmnhdr.field.startSymbolId = startSymbolId;
    apphdr->cmnhdr.numOfSections = 1;
    apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
    apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

    struct xran_cp_radioapp_section1 *sec =
        (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1));
    memset(sec, 0, sizeof(*sec));
    sec->hdr.u.s1.numSymbol = 1;
    sec->hdr.u.s1.beamId = beam_id;
    sec->hdr.u1.common.sectionId = 0;
    sec->hdr.u1.common.startPrbc = 0;
    sec->hdr.u1.common.numPrbc = 10;
    xran_swap_be64_inplace(sec);
    handle_cplane_packet(ctx, c_mbuf);
  }

  const uint16_t beam_id2 = beam_id + 1;
  // A third section for the same eaxc, new sectionId, a *different* beamId, and a disjoint PRB
  // range - accepted as a genuinely separate stream (sub-band precoding), not rejected.
  {
    struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
    struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
    ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);

    struct xran_cp_radioapp_section1_header *apphdr =
        (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1_header));
    memset(apphdr, 0, sizeof(*apphdr));
    apphdr->cmnhdr.field.dataDirection = XRAN_DIR_DL;
    apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
    apphdr->cmnhdr.field.frameId = frameId;
    apphdr->cmnhdr.field.subframeId = subframeId;
    apphdr->cmnhdr.field.slotId = slotId;
    apphdr->cmnhdr.field.startSymbolId = startSymbolId;
    apphdr->cmnhdr.numOfSections = 1;
    apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
    apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

    struct xran_cp_radioapp_section1 *sec =
        (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1));
    memset(sec, 0, sizeof(*sec));
    sec->hdr.u.s1.numSymbol = 1;
    sec->hdr.u.s1.beamId = beam_id2;
    sec->hdr.u1.common.sectionId = 2; // new sectionId, not a duplicate
    sec->hdr.u1.common.startPrbc = 20;
    sec->hdr.u1.common.numPrbc = 10;
    xran_swap_be64_inplace(sec);
    handle_cplane_packet(ctx, c_mbuf);
  }

  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_dup == 1);
  assert(stats.cplane_err_dup_dl == 1);
  assert(stats.dl_stream_pool_exhausted == 0);
  assert(stats.dl_stream_sections_exhausted == 0);

  current_sym += 3;
  handle_absolute_symbol_tick(ctx, current_sym);

  // Three U-Plane packets: two for beam_id's merged sections, one for beam_id2's separate section.
  int all_section_ids[3] = {section_ids[0], section_ids[1], 2};
  int all_start_prbc[3] = {start_prbc[0], start_prbc[1], 20};
  int all_num_prbc[3] = {num_prbc[0], num_prbc[1], 10};
  uint16_t patterns[3] = {0x1111, 0x2222, 0x3333};
  for (int i = 0; i < 3; i++) {
    struct rte_mbuf *u_mbuf = rte_pktmbuf_alloc(mp);
    struct xran_ecpri_hdr *u_ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct xran_ecpri_hdr));
    u_ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);

    struct radio_app_common_hdr *u_app =
        (struct radio_app_common_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct radio_app_common_hdr));
    u_app->frame_id = frameId;
    u_app->sf_slot_sym.subframe_id = subframeId;
    u_app->sf_slot_sym.slot_id = slotId;
    u_app->sf_slot_sym.symb_id = startSymbolId;
    u_app->sf_slot_sym.value = rte_cpu_to_be_16(u_app->sf_slot_sym.value);

    struct data_section_hdr *u_data = (struct data_section_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct data_section_hdr));
    u_data->fields.num_prbu = all_num_prbc[i];
    u_data->fields.start_prbu = all_start_prbc[i];
    u_data->fields.sect_id = all_section_ids[i];
    u_data->fields.all_bits = rte_cpu_to_be_32(u_data->fields.all_bits);

    uint16_t *iq = (uint16_t *)rte_pktmbuf_append(u_mbuf, all_num_prbc[i] * 12 * 4);
    assert(iq != NULL);
    for (int j = 0; j < all_num_prbc[i] * 12 * 2; j++) {
      iq[j] = rte_cpu_to_be_16(patterns[i]);
    }

    handle_uplane_packet(ctx, u_mbuf);
  }

  get_packet_processor_stats(ctx, &stats);
  assert(stats.uplane_err_early == 0);
  assert(stats.uplane_err_late == 0);
  assert(stats.uplane_missing_cplane == 0);

  current_sym += 10;
  handle_absolute_symbol_tick(ctx, current_sym);

  uint32_t *txdataF[4] = {0};
  uint32_t output_iq[273 * 12] = {0};
  txdataF[0] = output_iq;

  int frame, slot, symbol;
  uint64_t hyper_frame;
  uint16_t beam_ids[1] = {0};
  dl_iq_stream_t dl_streams[MAX_DL_FRAGMENTS_PER_SYMBOL];
  uint32_t dl_iq_arena[DL_IQ_ARENA_PRBS(273) * 12];
  do {
    int n = read_dl_iq_streams(ctx, dl_streams, dl_iq_arena, MAX_DL_FRAGMENTS_PER_SYMBOL, &hyper_frame, &frame, &slot, &symbol);
    test_assemble_streams(txdataF, 1, 273, dl_streams, n, beam_ids);
  } while (!(frame == frameId && slot == slot_in_frame && symbol == startSymbolId));

  // beam_id covers 20 PRBs total (2 merged sections) vs. beam_id2's 10 - the representative beam
  // for a single-beam-per-antenna consumer must be the larger one.
  assert(beam_ids[0] == beam_id);
  uint16_t *out_iq = (uint16_t *)output_iq;
  for (int prb = 0; prb < 30; prb++) {
    uint16_t expected = prb < 10 ? patterns[0] : prb < 20 ? patterns[1] : patterns[2];
    for (int sc = 0; sc < 12; sc++) {
      int idx = prb * 12 + sc;
      assert(out_iq[2 * idx] == expected);
      assert(out_iq[2 * idx + 1] == expected);
    }
  }

  get_packet_processor_stats(ctx, &stats);
  assert(stats.dl_stream_pool_exhausted == 0);
  assert(stats.dl_stream_sections_exhausted == 0);
  assert(stats.dl_fragments_pool_exhausted == 0);

  cleanup_packet_processor(ctx);
  printf("DL multi-section same-beam merge passed!\n");
}

void test_frame_wrap_around()
{
  printf("Testing frame wrap around...\n");
  int mu = 1; // 30kHz
  int slots_per_subframe = 1 << mu;
  void *ctx = init_packet_processor(mu,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  // Total symbols = 5 slots * 14 = 70.
  // DL symbols: 0 to 2*14-1 = 27.
  // target_sym = 71680. 71680 % 70 = 0 (DL symbol)
  uint64_t current_sym = 256 * 14 * 10 * slots_per_subframe - 7;
  handle_absolute_symbol_tick(ctx, current_sym);

  int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  uint64_t target_sym = current_sym + 7;

  // 1. C-plane packet
  struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);

  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_DL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;

  apphdr->cmnhdr.field.frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  apphdr->cmnhdr.field.subframeId = slot_in_frame / slots_per_subframe;
  apphdr->cmnhdr.field.slotId = slot_in_frame % slots_per_subframe;
  apphdr->cmnhdr.field.startSymbolId = target_sym % 14;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

  struct xran_cp_radioapp_section1 *sec =
      (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s1.numSymbol = 1;
  sec->hdr.u1.common.numPrbc = 1;
  xran_swap_be64_inplace(sec);

  handle_cplane_packet(ctx, c_mbuf);

  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_early == 0);
  assert(stats.cplane_err_late == 0);
  assert(stats.total_cplane == 1);
  assert(stats.dl_tdd_mismatch == 0);
  assert(stats.ul_tdd_mismatch == 0);

  // Advance time so U-plane is in valid range
  current_sym += 3; // 279
  handle_absolute_symbol_tick(ctx, current_sym);

  // 2. U-plane packet
  struct rte_mbuf *u_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *u_ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct xran_ecpri_hdr));
  u_ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0); // Ant 0

  struct radio_app_common_hdr *u_app =
      (struct radio_app_common_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct radio_app_common_hdr));
  u_app->frame_id = (target_sym / num_symbols_per_frame) % 256;
  u_app->sf_slot_sym.subframe_id = slot_in_frame / slots_per_subframe;
  u_app->sf_slot_sym.slot_id = slot_in_frame % slots_per_subframe;
  u_app->sf_slot_sym.symb_id = target_sym % 14;
  u_app->sf_slot_sym.value = rte_cpu_to_be_16(u_app->sf_slot_sym.value);

  struct data_section_hdr *u_data = (struct data_section_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct data_section_hdr));
  u_data->fields.num_prbu = 1; // 1 PRB for testing
  u_data->fields.start_prbu = 0;
  u_data->fields.sect_id = 0;
  u_data->fields.all_bits = rte_cpu_to_be_32(u_data->fields.all_bits);

  handle_uplane_packet(ctx, u_mbuf);

  get_packet_processor_stats(ctx, &stats);
  assert(stats.uplane_err_early == 0);
  assert(stats.uplane_err_late == 0);
  assert(stats.dl_tdd_mismatch == 0);
  assert(stats.ul_tdd_mismatch == 0);

  // 3. Advance to trigger window expiry and job completion
  current_sym += 10;
  handle_absolute_symbol_tick(ctx, current_sym);

  uint32_t *txdataF[4] = {0};
  uint32_t output_iq[273 * 12] = {0};
  txdataF[0] = output_iq;

  int frame, slot, symbol;
  uint64_t hyper_frame;
  dl_iq_stream_t dl_streams[MAX_DL_FRAGMENTS_PER_SYMBOL];
  uint32_t dl_iq_arena[DL_IQ_ARENA_PRBS(273) * 12];
  do {
    int n = read_dl_iq_streams(ctx, dl_streams, dl_iq_arena, MAX_DL_FRAGMENTS_PER_SYMBOL, &hyper_frame, &frame, &slot, &symbol);
    test_assemble_streams(txdataF, 1, 273, dl_streams, n, NULL);
  } while (!(frame == (target_sym / num_symbols_per_frame) % 1024 && slot == slot_in_frame && symbol == target_sym % 14));

  assert(frame == (target_sym / num_symbols_per_frame) % 1024);
  assert(symbol == target_sym % 14);

  cleanup_packet_processor(ctx);
  printf("Frame wrap around passed!\n");
}

// Sends a DL C-Plane message for eAxC 0 with one section of sectionId 0 and num_symbols symbols, starting at target_sym
// (numerology 1)
static void send_dl_cplane_multi_symbol(void *ctx, uint64_t target_sym, int num_symbols)
{
  const int num_symbols_per_frame = 10 * 2 * 14;
  struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0); // Ant 0

  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_DL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;

  apphdr->cmnhdr.field.frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  apphdr->cmnhdr.field.subframeId = slot_in_frame / 2;
  apphdr->cmnhdr.field.slotId = slot_in_frame % 2;
  apphdr->cmnhdr.field.startSymbolId = target_sym % 14;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

  struct xran_cp_radioapp_section1 *sec =
      (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s1.numSymbol = num_symbols;
  sec->hdr.u1.common.numPrbc = 1;
  xran_swap_be64_inplace(sec);

  handle_cplane_packet(ctx, c_mbuf);
}

void test_cplane_14_symbols()
{
  printf("Testing 1 C-plane message for 14 symbols...\n");
  int mu = 1; // 30kHz
  // T2a_cp_max is widened to 900uS: a single section spanning 14 symbols needs its LAST symbol to
  // still be within T2a_min_cp of "now" too (each symbol has its own individual C-Plane deadline,
  // not just the section's first symbol), so the window has to be at least ~14 symbols wide.
  void *ctx = init_packet_processor(mu,
                                    273,
                                    200,
                                    900,
                                    100,
                                    300,
                                    5,
                                    0,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  uint64_t current_sym = 1000;
  handle_absolute_symbol_tick(ctx, current_sym);

  // T2a_min_cp_sym_diff=5, T2a_max_cp_sym_diff=25. Symbol i of the section sits at diff+i, so with
  // diff=10 the first symbol (i=0) is at 10 (>=5) and the last (i=13) is at 23 (<=25) - both stay
  // comfortably inside the window.
  uint64_t target_sym = current_sym + 10;
  const int num_symbols_per_frame = 10 * 2 * 14;

  // 1. A section whose last symbol (diff 20 + 13 = 33) is past T2a_max_cp_sym_diff is early: none of its symbols
  // is registered, so the next section with the same sectionId and overlapping symbols isn't a duplicate
  send_dl_cplane_multi_symbol(ctx, current_sym + 20, 14);
  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_early == 1);

  // 2. C-plane packet with numSymbol = 14
  send_dl_cplane_multi_symbol(ctx, target_sym, 14);

  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_early == 1);
  assert(stats.cplane_err_late == 0);
  assert(stats.cplane_err_dup_dl == 0);
  assert(stats.total_cplane == 2);
  assert(stats.dl_tdd_mismatch == 0);
  assert(stats.ul_tdd_mismatch == 0);

  // 3. Advance time so we can send U-plane for ALL 14 symbols. target_sym - current_sym must land
  // within U-Plane's own [T2a_min_up_dl_sym_diff, T2a_max_up_dl_sym_diff] = [2, 8] window and stay
  // there as both advance together below.
  current_sym += 6;
  handle_absolute_symbol_tick(ctx, current_sym);

  for (int i = 0; i < 14; i++) {
    struct rte_mbuf *u_mbuf = rte_pktmbuf_alloc(mp);
    struct xran_ecpri_hdr *u_ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct xran_ecpri_hdr));
    u_ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0); // Ant 0

    struct radio_app_common_hdr *u_app =
        (struct radio_app_common_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct radio_app_common_hdr));
    uint64_t sym_i = target_sym + i;
    u_app->frame_id = (sym_i / num_symbols_per_frame) % 256;
    int sf_slot_in_frame = (sym_i % num_symbols_per_frame) / 14;
    u_app->sf_slot_sym.subframe_id = sf_slot_in_frame / 2;
    u_app->sf_slot_sym.slot_id = sf_slot_in_frame % 2;
    u_app->sf_slot_sym.symb_id = sym_i % 14;
    u_app->sf_slot_sym.value = rte_cpu_to_be_16(u_app->sf_slot_sym.value);

    struct data_section_hdr *u_data = (struct data_section_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct data_section_hdr));
    u_data->fields.num_prbu = 1; // 1 PRB for testing
    u_data->fields.start_prbu = 0;
    u_data->fields.sect_id = 0;
    u_data->fields.all_bits = rte_cpu_to_be_32(u_data->fields.all_bits);

    // IQ Data
    uint16_t *iq = (uint16_t *)rte_pktmbuf_append(u_mbuf, 1 * 12 * 4); // 1 PRB * 12 SC * 4 bytes
    assert(iq != NULL);
    iq[0] = rte_cpu_to_be_16(i);

    handle_uplane_packet(ctx, u_mbuf);

    // Advance tick so next symbol's U-plane is timely
    current_sym++;
    handle_absolute_symbol_tick(ctx, current_sym);
  }

  get_packet_processor_stats(ctx, &stats);
  assert(stats.uplane_err_early == 0);
  assert(stats.uplane_err_late == 0);
  assert(stats.dl_tdd_mismatch == 0);
  assert(stats.ul_tdd_mismatch == 0);

  // 4. Advance to trigger window expiry and job completion
  current_sym += 15;
  handle_absolute_symbol_tick(ctx, current_sym);

  uint32_t *txdataF[4] = {0};
  uint32_t output_iq[273 * 12] = {0};
  txdataF[0] = output_iq;

  dl_iq_stream_t dl_streams[MAX_DL_FRAGMENTS_PER_SYMBOL];
  uint32_t dl_iq_arena[DL_IQ_ARENA_PRBS(273) * 12];
  for (int i = 0; i < 14; i++) {
    int frame, slot, symbol;
    uint64_t hyper_frame;
    uint64_t sym_i = target_sym + i;
    int sym_i_slot_in_frame = (sym_i % num_symbols_per_frame) / 14;
    do {
      int n = read_dl_iq_streams(ctx, dl_streams, dl_iq_arena, MAX_DL_FRAGMENTS_PER_SYMBOL, &hyper_frame, &frame, &slot, &symbol);
      test_assemble_streams(txdataF, 1, 273, dl_streams, n, NULL);
    } while (!(frame == (sym_i / num_symbols_per_frame) % 1024 && slot == sym_i_slot_in_frame && symbol == sym_i % 14));

    assert(frame == (sym_i / num_symbols_per_frame) % 1024);
    assert(symbol == sym_i % 14);
    uint16_t *out_iq = (uint16_t *)output_iq;
    assert(out_iq[0] == i);
  }

  cleanup_packet_processor(ctx);
  printf("1 C-plane message for 14 symbols passed!\n");
}

void test_other_bw_16ant_prb_offset()
{
  printf("Testing other bandwidth, %d antennas, and PRB offset...\n", MAX_ANTENNAS);
  const int nb_ant = MAX_ANTENNAS; // every RU port: 16 DL layers on eAxCs 0..15, as cuBB mMIMO sends them
  int mu = 1; // 30kHz
  int num_prb = 106; // Different bandwidth
  void *ctx = init_packet_processor(mu,
                                    num_prb,
                                    200,
                                    400,
                                    100,
                                    300,
                                    4,
                                    4,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  uint64_t current_sym = 1000;
  handle_absolute_symbol_tick(ctx, current_sym);

  uint64_t target_sym = current_sym + 7;

  int num_symbols_per_frame = 10 * 2 * 14;
  int frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  int subframeId = slot_in_frame / 2;
  int slotId = slot_in_frame % 2;
  int startSymbolId = target_sym % 14;

  // One C-Plane packet per antenna (eAxC)
  for (int ant = 0; ant < nb_ant; ant++) {
    struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
    struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
    ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, ant);

    struct xran_cp_radioapp_section1_header *apphdr =
        (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1_header));
    memset(apphdr, 0, sizeof(*apphdr));
    apphdr->cmnhdr.field.dataDirection = XRAN_DIR_DL;
    apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
    apphdr->cmnhdr.field.frameId = frameId;
    apphdr->cmnhdr.field.subframeId = subframeId;
    apphdr->cmnhdr.field.slotId = slotId;
    apphdr->cmnhdr.field.startSymbolId = startSymbolId;
    apphdr->cmnhdr.numOfSections = 1;
    apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
    apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

    struct xran_cp_radioapp_section1 *sec =
        (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1));
    memset(sec, 0, sizeof(*sec));
    sec->hdr.u.s1.numSymbol = 1;
    sec->hdr.u1.common.startPrbc = 20; // PRB offset
    sec->hdr.u1.common.numPrbc = 20; // subset of PRBs
    xran_swap_be64_inplace(sec);
    handle_cplane_packet(ctx, c_mbuf);
  }

  current_sym += 3;
  handle_absolute_symbol_tick(ctx, current_sym);

  // Send U-plane packets for all antennas
  for (int ant = 0; ant < nb_ant; ant++) {
    struct rte_mbuf *u_mbuf = rte_pktmbuf_alloc(mp);
    struct xran_ecpri_hdr *u_ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct xran_ecpri_hdr));
    u_ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, ant);

    struct radio_app_common_hdr *u_app =
        (struct radio_app_common_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct radio_app_common_hdr));
    u_app->frame_id = frameId;
    u_app->sf_slot_sym.subframe_id = subframeId;
    u_app->sf_slot_sym.slot_id = slotId;
    u_app->sf_slot_sym.symb_id = startSymbolId;
    u_app->sf_slot_sym.value = rte_cpu_to_be_16(u_app->sf_slot_sym.value);

    struct data_section_hdr *u_data = (struct data_section_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct data_section_hdr));
    u_data->fields.num_prbu = 20;
    u_data->fields.start_prbu = 20; // Match C-plane
    u_data->fields.sect_id = 0;
    u_data->fields.all_bits = rte_cpu_to_be_32(u_data->fields.all_bits);

    uint16_t *iq = (uint16_t *)rte_pktmbuf_append(u_mbuf, 20 * 12 * 4); // 20 PRBs
    assert(iq != NULL);
    for (int j = 0; j < 20 * 12 * 2; j++) {
      iq[j] = rte_cpu_to_be_16(ant + 1); // Specific pattern per antenna
    }

    handle_uplane_packet(ctx, u_mbuf);
  }

  current_sym += 10;
  handle_absolute_symbol_tick(ctx, current_sym);

  uint32_t iq_buf[MAX_ANTENNAS][106 * 12] = {0};
  uint32_t *txdataF[MAX_ANTENNAS];
  for (int ant = 0; ant < nb_ant; ant++)
    txdataF[ant] = iq_buf[ant];

  int frame, slot, symbol;
  uint64_t hyper_frame;
  dl_iq_stream_t dl_streams[MAX_DL_FRAGMENTS_PER_SYMBOL];
  uint32_t dl_iq_arena[DL_IQ_ARENA_PRBS(106) * 12];
  do {
    int n = read_dl_iq_streams(ctx, dl_streams, dl_iq_arena, MAX_DL_FRAGMENTS_PER_SYMBOL, &hyper_frame, &frame, &slot, &symbol);
    test_assemble_streams(txdataF, nb_ant, 106, dl_streams, n, NULL);
  } while (!(frame == frameId && symbol == startSymbolId));

  // Verify memory contents for each antenna
  for (int ant = 0; ant < nb_ant; ant++) {
    uint16_t *out_iq = (uint16_t *)txdataF[ant];
    for (int prb = 0; prb < num_prb; prb++) {
      for (int sc = 0; sc < 12; sc++) {
        int idx = prb * 12 + sc;
        if (prb >= 20 && prb < 40) {
          assert(out_iq[2 * idx] == ant + 1);
          assert(out_iq[2 * idx + 1] == ant + 1);
        } else {
          // Unused PRBs should be zero
          assert(out_iq[2 * idx] == 0);
          assert(out_iq[2 * idx + 1] == 0);
        }
      }
    }
  }

  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.dl_tdd_mismatch == 0);
  assert(stats.ul_tdd_mismatch == 0);
  assert(stats.invalid_eaxc_id == 0);

  cleanup_packet_processor(ctx);
  printf("Other bandwidth, %d antennas, and PRB offset passed!\n", MAX_ANTENNAS);
}

// A 273-PRB symbol on 4 antennas, each antenna's IQ split into 10 uncompressed U-Plane fragments
// (what MTU 1500 forces): 40 fragments must all be stored and read back, none dropped.
void test_dl_wideband_fragments_4ant()
{
  printf("Testing 273 PRB, 4 antennas, 10 DL fragments per antenna...\n");
  const int num_prb = 273;
  const int nb_ant = 4;
  const int frag_prb = 28; // 9 x 28 + 21 = 273
  void *ctx = init_packet_processor(1,
                                    num_prb,
                                    200,
                                    400,
                                    100,
                                    300,
                                    nb_ant,
                                    nb_ant,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  uint64_t current_sym = 1000;
  handle_absolute_symbol_tick(ctx, current_sym);
  uint64_t target_sym = current_sym + 7;
  int num_symbols_per_frame = 10 * 2 * 14;
  int frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  int subframeId = slot_in_frame / 2;
  int slotId = slot_in_frame % 2;
  int startSymbolId = target_sym % 14;

  for (int ant = 0; ant < nb_ant; ant++) {
    struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
    struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
    ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, ant);
    struct xran_cp_radioapp_section1_header *apphdr =
        (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1_header));
    memset(apphdr, 0, sizeof(*apphdr));
    apphdr->cmnhdr.field.dataDirection = XRAN_DIR_DL;
    apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
    apphdr->cmnhdr.field.frameId = frameId;
    apphdr->cmnhdr.field.subframeId = subframeId;
    apphdr->cmnhdr.field.slotId = slotId;
    apphdr->cmnhdr.field.startSymbolId = startSymbolId;
    apphdr->cmnhdr.numOfSections = 1;
    apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
    apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);
    struct xran_cp_radioapp_section1 *sec =
        (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1));
    memset(sec, 0, sizeof(*sec));
    sec->hdr.u.s1.numSymbol = 1;
    sec->hdr.u1.common.startPrbc = 0;
    sec->hdr.u1.common.numPrbc = 0; // 0 = all PRBs
    xran_swap_be64_inplace(sec);
    handle_cplane_packet(ctx, c_mbuf);
  }

  current_sym += 3;
  handle_absolute_symbol_tick(ctx, current_sym);

  int num_frags = 0;
  for (int ant = 0; ant < nb_ant; ant++) {
    for (int start = 0; start < num_prb; start += frag_prb) {
      const int n = start + frag_prb <= num_prb ? frag_prb : num_prb - start;
      struct rte_mbuf *u_mbuf = rte_pktmbuf_alloc(mp);
      assert(u_mbuf != NULL);
      struct xran_ecpri_hdr *u_ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct xran_ecpri_hdr));
      u_ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, ant);
      struct radio_app_common_hdr *u_app =
          (struct radio_app_common_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct radio_app_common_hdr));
      u_app->frame_id = frameId;
      u_app->sf_slot_sym.subframe_id = subframeId;
      u_app->sf_slot_sym.slot_id = slotId;
      u_app->sf_slot_sym.symb_id = startSymbolId;
      u_app->sf_slot_sym.value = rte_cpu_to_be_16(u_app->sf_slot_sym.value);
      struct data_section_hdr *u_data = (struct data_section_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct data_section_hdr));
      u_data->fields.num_prbu = n;
      u_data->fields.start_prbu = start;
      u_data->fields.sect_id = 0;
      u_data->fields.all_bits = rte_cpu_to_be_32(u_data->fields.all_bits);
      uint16_t *iq = (uint16_t *)rte_pktmbuf_append(u_mbuf, n * 12 * 4);
      assert(iq != NULL);
      for (int j = 0; j < n * 12 * 2; j++) {
        iq[j] = rte_cpu_to_be_16(ant * 1000 + start + j / 24); // unique per antenna and PRB
      }
      handle_uplane_packet(ctx, u_mbuf);
      num_frags++;
    }
  }
  assert(num_frags == 40);

  current_sym += 10;
  handle_absolute_symbol_tick(ctx, current_sym);

  static uint32_t out_iq[4][273 * 12];
  uint32_t *txdataF[4] = {out_iq[0], out_iq[1], out_iq[2], out_iq[3]};
  int frame, slot, symbol;
  uint64_t hyper_frame;
  dl_iq_stream_t dl_streams[MAX_DL_FRAGMENTS_PER_SYMBOL];
  static uint32_t dl_iq_arena[DL_IQ_ARENA_PRBS(273) * 12];
  int n_read = 0;
  do {
    n_read = read_dl_iq_streams(ctx, dl_streams, dl_iq_arena, MAX_DL_FRAGMENTS_PER_SYMBOL, &hyper_frame, &frame, &slot, &symbol);
    test_assemble_streams(txdataF, nb_ant, num_prb, dl_streams, n_read, NULL);
  } while (!(frame == frameId && symbol == startSymbolId));
  assert(n_read == 40);

  for (int ant = 0; ant < nb_ant; ant++) {
    const uint16_t *o = (const uint16_t *)txdataF[ant];
    for (int prb = 0; prb < num_prb; prb++) {
      for (int k = 0; k < 24; k++) {
        assert(o[prb * 24 + k] == ant * 1000 + prb);
      }
    }
  }

  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.dl_fragments_pool_exhausted == 0);
  cleanup_packet_processor(ctx);
  printf("273 PRB, 4 antennas, 10 DL fragments per antenna passed!\n");
}

int g_packets_sent = 0;

int test_send_mbuf_no_frag(void *io_controller, struct rte_mbuf **mbufs, uint32_t num_mbufs)
{
  for (uint32_t i = 0; i < num_mbufs; i++) {
    struct rte_mbuf *mbuf = mbufs[i];
    size_t size = rte_pktmbuf_pkt_len(mbuf) + 14;
    g_packets_sent++;
    struct xran_ecpri_hdr *sent_ecpri = rte_pktmbuf_mtod((struct rte_mbuf *)mbuf, struct xran_ecpri_hdr *);
    struct radio_app_common_hdr *sent_app = (struct radio_app_common_hdr *)(sent_ecpri + 1);
    struct data_section_hdr *sent_sec = (struct data_section_hdr *)(sent_app + 1);
    sent_sec->fields.all_bits = rte_be_to_cpu_32(sent_sec->fields.all_bits);

    size_t expected_header_len = sizeof(struct xran_ecpri_hdr) + sizeof(struct radio_app_common_hdr)
                                 + sizeof(struct data_section_hdr);

    // In this test, we expect exactly 20 PRBs in a single packet
    assert(sent_sec->fields.num_prbu == (uint8_t)XRAN_CONVERT_NUMPRBC(20));
    assert(sent_sec->fields.start_prbu == 0);
    // size includes 14 bytes ethernet header
    assert(size == expected_header_len + 20 * 12 * 4 + 14);

    rte_pktmbuf_free(mbuf);
  }
  return num_mbufs;
}

int test_send_mbuf_prach(void *io_controller, struct rte_mbuf **mbufs, uint32_t num_mbufs)
{
  for (uint32_t i = 0; i < num_mbufs; i++) {
    struct rte_mbuf *mbuf = mbufs[i];
    size_t size = rte_pktmbuf_pkt_len(mbuf) + 14;
    g_packets_sent++;
    struct xran_ecpri_hdr *sent_ecpri = rte_pktmbuf_mtod((struct rte_mbuf *)mbuf, struct xran_ecpri_hdr *);
    struct radio_app_common_hdr *sent_app = (struct radio_app_common_hdr *)(sent_ecpri + 1);
    struct data_section_hdr *sent_sec = (struct data_section_hdr *)(sent_app + 1);
    sent_sec->fields.all_bits = rte_be_to_cpu_32(sent_sec->fields.all_bits);

    size_t expected_header_len =
        sizeof(struct xran_ecpri_hdr) + sizeof(struct radio_app_common_hdr) + sizeof(struct data_section_hdr);

    // In this test, we expect exactly 20 PRBs in the header
    assert(sent_sec->fields.num_prbu == (uint8_t)XRAN_CONVERT_NUMPRBC(20));
    assert(sent_sec->fields.start_prbu == 0);
    // size includes 14 bytes ethernet header.
    assert(size == expected_header_len + 20 * 12 * 4 + 14);
    uint16_t *payload = (uint16_t *)(sent_sec + 1);
    for (int j = 0; j < TEST_PRACH_KBAR; j++)
      assert(payload[j] == 0);
    for (int j = 0; j < 139 * 2; j++)
      assert(rte_be_to_cpu_16(payload[TEST_PRACH_KBAR + j]) == j + 1);
    for (int j = TEST_PRACH_KBAR + 139 * 2; j < 20 * 12 * 2; j++)
      assert(payload[j] == 0);

    rte_pktmbuf_free(mbuf);
  }
  return num_mbufs;
}

int test_send_mbuf_frag(void *io_controller, struct rte_mbuf **mbufs, uint32_t num_mbufs)
{
  for (uint32_t i = 0; i < num_mbufs; i++) {
    struct rte_mbuf *mbuf = mbufs[i];
    size_t size = rte_pktmbuf_pkt_len(mbuf) + 14;
    g_packets_sent++;
    struct xran_ecpri_hdr *sent_ecpri = rte_pktmbuf_mtod((struct rte_mbuf *)mbuf, struct xran_ecpri_hdr *);
    struct radio_app_common_hdr *sent_app = (struct radio_app_common_hdr *)(sent_ecpri + 1);
    struct data_section_hdr *sent_sec = (struct data_section_hdr *)(sent_app + 1);
    sent_sec->fields.all_bits = rte_be_to_cpu_32(sent_sec->fields.all_bits);

    size_t expected_header_len = sizeof(struct xran_ecpri_hdr) + sizeof(struct radio_app_common_hdr)
                                 + sizeof(struct data_section_hdr);

    if (g_packets_sent == 1) {
      // First fragment: 30 PRBs
      assert(sent_sec->fields.num_prbu == (uint8_t)XRAN_CONVERT_NUMPRBC(30));
      assert(sent_sec->fields.start_prbu == 0);
      assert(size == expected_header_len + 30 * 12 * 4 + 14);
    } else if (g_packets_sent == 2) {
      // Second fragment: 10 PRBs
      assert(sent_sec->fields.num_prbu == (uint8_t)XRAN_CONVERT_NUMPRBC(10));
      assert(sent_sec->fields.start_prbu == 30);
      assert(size == expected_header_len + 10 * 12 * 4 + 14);
    }
    rte_pktmbuf_free(mbuf);
  }
  return num_mbufs;
}

int test_send_mbuf_large_mtu(void *io_controller, struct rte_mbuf **mbufs, uint32_t num_mbufs)
{
  for (uint32_t i = 0; i < num_mbufs; i++) {
    struct rte_mbuf *mbuf = mbufs[i];
    size_t size = rte_pktmbuf_pkt_len(mbuf) + 14;
    g_packets_sent++;
    struct xran_ecpri_hdr *sent_ecpri = rte_pktmbuf_mtod((struct rte_mbuf *)mbuf, struct xran_ecpri_hdr *);
    struct radio_app_common_hdr *sent_app = (struct radio_app_common_hdr *)(sent_ecpri + 1);
    struct data_section_hdr *sent_sec = (struct data_section_hdr *)(sent_app + 1);
    sent_sec->fields.all_bits = rte_be_to_cpu_32(sent_sec->fields.all_bits);

    size_t expected_header_len = sizeof(struct xran_ecpri_hdr) + sizeof(struct radio_app_common_hdr)
                                 + sizeof(struct data_section_hdr);

    // With MTU 9600, 100 PRBs should fit in a single packet
    assert(g_packets_sent == 1);
    assert(sent_sec->fields.num_prbu == (uint8_t)XRAN_CONVERT_NUMPRBC(100));
    assert(sent_sec->fields.start_prbu == 0);

    // size should be trimmed to actual data, not full MTU
    size_t expected_data_len = 100 * 12 * 4;
    size_t expected_total_size = expected_header_len + expected_data_len + 14; // +14 for Ethernet
    assert(size == expected_total_size);
    assert(size < 9600); // Verify it's trimmed and not just MTU size

    rte_pktmbuf_free(mbuf);
  }
  return num_mbufs;
}

int test_send_mbuf_prb_offset(void *io_controller, struct rte_mbuf **mbufs, uint32_t num_mbufs)
{
  for (uint32_t i = 0; i < num_mbufs; i++) {
    struct rte_mbuf *mbuf = mbufs[i];
    g_packets_sent++;
    struct xran_ecpri_hdr *sent_ecpri = rte_pktmbuf_mtod((struct rte_mbuf *)mbuf, struct xran_ecpri_hdr *);
    struct radio_app_common_hdr *sent_app = (struct radio_app_common_hdr *)(sent_ecpri + 1);
    struct data_section_hdr *sent_sec = (struct data_section_hdr *)(sent_app + 1);
    sent_sec->fields.all_bits = rte_be_to_cpu_32(sent_sec->fields.all_bits);

    // We expect start_prbu = 10, num_prbu = 20
    assert(sent_sec->fields.start_prbu == 10);
    assert(sent_sec->fields.num_prbu == (uint8_t)XRAN_CONVERT_NUMPRBC(20));

    // Check data: should match the offset in txdataF
    uint32_t *iq =
        (uint32_t *)((uint8_t *)sent_sec + sizeof(struct data_section_hdr));
    assert(rte_be_to_cpu_32(iq[0]) == 0x10101010);

    rte_pktmbuf_free(mbuf);
  }
  return num_mbufs;
}

int test_send_mbuf_ul_bfp(void *io_controller, struct rte_mbuf **mbufs, uint32_t num_mbufs)
{
  for (uint32_t i = 0; i < num_mbufs; i++) {
    struct rte_mbuf *mbuf = mbufs[i];
    g_packets_sent++;

    struct xran_ecpri_hdr *sent_ecpri = rte_pktmbuf_mtod(mbuf, struct xran_ecpri_hdr *);
    struct radio_app_common_hdr *sent_app = (struct radio_app_common_hdr *)(sent_ecpri + 1);
    struct data_section_hdr *sent_sec = (struct data_section_hdr *)(sent_app + 1);
    sent_sec->fields.all_bits = rte_be_to_cpu_32(sent_sec->fields.all_bits);

    struct data_section_compression_hdr *sent_comp = (struct data_section_compression_hdr *)(sent_sec + 1);
    assert(sent_comp->ud_comp_hdr.ud_comp_meth == FH_COMP_BFP);
    assert(sent_comp->ud_comp_hdr.ud_iq_width == (uint8_t)XRAN_CONVERT_IQWIDTH(g_ul_test_iq_width));

    int num_prb = sent_sec->fields.num_prbu == 0 ? 273 : (int)sent_sec->fields.num_prbu;
    size_t header_len = sizeof(struct xran_ecpri_hdr) + sizeof(struct radio_app_common_hdr)
                        + sizeof(struct data_section_hdr) + sizeof(struct data_section_compression_hdr);
    size_t payload_len = rte_pktmbuf_pkt_len(mbuf) - header_len;
    assert(payload_len == (size_t)FH_COMP_PRB_BYTES(g_ul_test_iq_width) * num_prb);

    const int8_t *payload = (const int8_t *)(sent_comp + 1);
    fh_decompress_prbs(FH_COMP_BFP, g_ul_test_iq_width, num_prb, payload, g_ul_recovered_iq);

    rte_pktmbuf_free(mbuf);
  }
  return num_mbufs;
}

void test_uplink_basic()
{
  printf("Testing basic uplink...\n");
  int mu = 1;
  int num_prb = 100;
  g_packets_sent = 0;
  void *ctx = init_packet_processor(mu,
                                    num_prb,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf_no_frag,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  // Pattern: 5 slots, 2 DL, 2 UL. Symbols 0-27 DL, 42-69 UL.
  uint64_t current_sym = 47; // 47 % 70 = 47 (UL)
  handle_absolute_symbol_tick(ctx, current_sym);

  uint64_t target_sym = current_sym + 5; // 52 % 70 = 52 (UL)
  int slots_per_subframe = 1 << mu;
  int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  int frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  int subframeId = slot_in_frame / slots_per_subframe;
  int slotId = slot_in_frame % slots_per_subframe;
  int startSymbolId = target_sym % 14;

  // 1. Send Uplink C-plane for 20 PRBs
  struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);

  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_UL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
  apphdr->cmnhdr.field.frameId = frameId;
  apphdr->cmnhdr.field.subframeId = subframeId;
  apphdr->cmnhdr.field.slotId = slotId;
  apphdr->cmnhdr.field.startSymbolId = startSymbolId;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

  struct xran_cp_radioapp_section1 *sec =
      (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s1.numSymbol = 1;
  sec->hdr.u1.common.numPrbc = 20;
  sec->hdr.u1.common.startPrbc = 0;
  sec->hdr.u1.common.sectionId = 123;
  xran_swap_be64_inplace(sec);

  handle_cplane_packet(ctx, c_mbuf);

  // 2. Poll the UL job created by handle_cplane_packet and call write_ul_iq
  ul_job_t job;
  int poll_ret = poll_ul_job(ctx, &job);
  assert(poll_ret == 0);
  assert(job.num_prb == 20);
  assert(job.start_prb == 0);
  assert(job.antenna_id == 0);

  uint32_t iq_input[100 * 12];
  for (int i = 0; i < 100 * 12; i++) {
    iq_input[i] = 0x11223344;
  }

  write_ul_iq(ctx, iq_input, startSymbolId, &job);

  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.dl_tdd_mismatch == 0);
  assert(stats.ul_tdd_mismatch == 0);
  assert(g_packets_sent == 1);

  cleanup_packet_processor(ctx);
  printf("Basic uplink passed!\n");
}

void test_uplink_fragmentation()
{
  printf("Testing uplink fragmentation...\n");
  int mu = 1;
  int num_prb = 100;
  g_packets_sent = 0;
  void *ctx = init_packet_processor(mu,
                                    num_prb,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf_frag,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  // Pattern: 5 slots, 2 DL, 2 UL. Symbols 0-27 DL, 42-69 UL.
  uint64_t current_sym = 1030; // 1030 % 70 = 50 (UL)
  handle_absolute_symbol_tick(ctx, current_sym);

  uint64_t target_sym = current_sym + 5; // 1035 % 70 = 55 (UL)
  int slots_per_subframe = 1 << mu;
  int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  int frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  int subframeId = slot_in_frame / slots_per_subframe;
  int slotId = slot_in_frame % slots_per_subframe;
  int startSymbolId = target_sym % 14;

  // 1. Send Uplink C-plane for 40 PRBs (should split into 30 + 10)
  struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);

  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_UL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
  apphdr->cmnhdr.field.frameId = frameId;
  apphdr->cmnhdr.field.subframeId = subframeId;
  apphdr->cmnhdr.field.slotId = slotId;
  apphdr->cmnhdr.field.startSymbolId = startSymbolId;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

  struct xran_cp_radioapp_section1 *sec =
      (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s1.numSymbol = 1;
  sec->hdr.u1.common.numPrbc = 40;
  sec->hdr.u1.common.startPrbc = 0;
  sec->hdr.u1.common.sectionId = 123;
  xran_swap_be64_inplace(sec);

  handle_cplane_packet(ctx, c_mbuf);

  // 2. Poll the UL job created by handle_cplane_packet and call write_ul_iq
  ul_job_t job;
  int poll_ret = poll_ul_job(ctx, &job);
  assert(poll_ret == 0);
  assert(job.num_prb == 40);
  assert(job.start_prb == 0);
  assert(job.antenna_id == 0);

  uint32_t iq_input[100 * 12];
  for (int i = 0; i < 100 * 12; i++) {
    iq_input[i] = 0x11223344;
  }

  write_ul_iq(ctx, iq_input, startSymbolId, &job);

  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.dl_tdd_mismatch == 0);
  assert(stats.ul_tdd_mismatch == 0);
  assert(g_packets_sent == 2);

  cleanup_packet_processor(ctx);
  printf("Uplink fragmentation passed!\n");
}

void test_uplink_large_mtu()
{
  printf("Testing uplink with large MTU (9600)...\n");
  int mu = 1;
  int num_prb = 273;
  g_packets_sent = 0;
  // Initialize with jumbo frame MTU
  void *ctx = init_packet_processor(mu,
                                    num_prb,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf_large_mtu,
                                    NULL,
                                    9600,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  // Pattern: 5 slots, 2 DL, 2 UL. Symbols 0-27 DL, 42-69 UL.
  uint64_t current_sym = 1030; // 1030 % 70 = 50 (UL)
  handle_absolute_symbol_tick(ctx, current_sym);

  uint64_t target_sym = current_sym + 5; // 1035 % 70 = 55 (UL)
  int slots_per_subframe = 1 << mu;
  int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  int frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  int subframeId = slot_in_frame / slots_per_subframe;
  int slotId = slot_in_frame % slots_per_subframe;
  int startSymbolId = target_sym % 14;

  // 1. Send Uplink C-plane for 100 PRBs
  struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);

  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_UL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
  apphdr->cmnhdr.field.frameId = frameId;
  apphdr->cmnhdr.field.subframeId = subframeId;
  apphdr->cmnhdr.field.slotId = slotId;
  apphdr->cmnhdr.field.startSymbolId = startSymbolId;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

  struct xran_cp_radioapp_section1 *sec =
      (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s1.numSymbol = 1;
  sec->hdr.u1.common.numPrbc = 100;
  sec->hdr.u1.common.startPrbc = 0;
  sec->hdr.u1.common.sectionId = 123;
  xran_swap_be64_inplace(sec);

  handle_cplane_packet(ctx, c_mbuf);

  // 2. Poll the UL job created by handle_cplane_packet and call write_ul_iq
  ul_job_t job;
  int poll_ret = poll_ul_job(ctx, &job);
  assert(poll_ret == 0);
  assert(job.num_prb == 100);
  assert(job.start_prb == 0);
  assert(job.antenna_id == 0);

  uint32_t iq_input[num_prb * 12];
  for (int i = 0; i < num_prb * 12; i++) {
    iq_input[i] = 0x55667788;
  }

  write_ul_iq(ctx, iq_input, startSymbolId, &job);

  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.dl_tdd_mismatch == 0);
  assert(stats.ul_tdd_mismatch == 0);
  assert(g_packets_sent == 1);

  cleanup_packet_processor(ctx);
  printf("Uplink large MTU passed!\n");
}

void test_uplink_prb_offset()
{
  printf("Testing uplink with PRB offset...\n");
  int mu = 1;
  int num_prb = 100;
  g_packets_sent = 0;
  void *ctx = init_packet_processor(mu,
                                    num_prb,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf_prb_offset,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  // Pattern: 5 slots, 2 DL, 2 UL. Symbols 0-27 DL, 42-69 UL.
  uint64_t current_sym = 1030; // 1030 % 70 = 50 (UL)
  handle_absolute_symbol_tick(ctx, current_sym);

  uint64_t target_sym = current_sym + 5; // 1035 % 70 = 55 (UL)
  int slots_per_subframe = 1 << mu;
  int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  int frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  int subframeId = slot_in_frame / slots_per_subframe;
  int slotId = slot_in_frame % slots_per_subframe;
  int startSymbolId = target_sym % 14;

  // 1. Send Uplink C-plane for 20 PRBs starting at PRB 10
  struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);

  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_UL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
  apphdr->cmnhdr.field.frameId = frameId;
  apphdr->cmnhdr.field.subframeId = subframeId;
  apphdr->cmnhdr.field.slotId = slotId;
  apphdr->cmnhdr.field.startSymbolId = startSymbolId;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

  struct xran_cp_radioapp_section1 *sec =
      (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s1.numSymbol = 1;
  sec->hdr.u1.common.numPrbc = 20;
  sec->hdr.u1.common.startPrbc = 10; // PRB offset 10
  sec->hdr.u1.common.sectionId = 123;
  xran_swap_be64_inplace(sec);

  handle_cplane_packet(ctx, c_mbuf);

  // 2. Poll the UL job created by handle_cplane_packet and call write_ul_iq
  ul_job_t job;
  int poll_ret = poll_ul_job(ctx, &job);
  assert(poll_ret == 0);
  assert(job.num_prb == 20);
  assert(job.start_prb == 10);
  assert(job.antenna_id == 0);

  uint32_t iq_input[100 * 12];
  memset(iq_input, 0, sizeof(iq_input));
  iq_input[10 * 12] = 0x10101010; // Mark PRB 10

  write_ul_iq(ctx, iq_input, startSymbolId, &job);

  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.dl_tdd_mismatch == 0);
  assert(stats.ul_tdd_mismatch == 0);
  assert(g_packets_sent == 1);

  cleanup_packet_processor(ctx);
  printf("Uplink PRB offset passed!\n");
}

// When set, every second call rejects its whole batch, like a transmit queue that is full.
static bool g_reject_every_other_send = false;
static int test_send_mbuf_sequence(void *io_controller, struct rte_mbuf **mbufs, uint32_t num_mbufs)
{
  static int call = 0;
  const bool reject = g_reject_every_other_send && (call++ & 1);
  uint8_t *expected = io_controller;
  for (uint32_t i = 0; i < num_mbufs; i++) {
    const struct xran_ecpri_hdr *hdr = rte_pktmbuf_mtod(mbufs[i], const struct xran_ecpri_hdr *);
    const uint16_t eaxc = rte_be_to_cpu_16(hdr->ecpri_xtc_id);
    assert(eaxc < 16);
    // A rejected packet keeps its number: the gap tells the O-DU that it was lost.
    assert(hdr->ecpri_seq_id.bits.seq_id == expected[eaxc]);
    expected[eaxc]++;
    g_packets_sent++;
    rte_pktmbuf_free(mbufs[i]);
  }
  return reject ? 0 : (int)num_mbufs;
}

static uint16_t g_last_eaxc;

static int test_send_mbuf_eaxc(void *io_controller, struct rte_mbuf **mbufs, uint32_t num_mbufs)
{
  for (uint32_t i = 0; i < num_mbufs; i++) {
    const struct xran_ecpri_hdr *hdr = rte_pktmbuf_mtod(mbufs[i], const struct xran_ecpri_hdr *);
    g_last_eaxc = rte_be_to_cpu_16(hdr->ecpri_xtc_id);
    g_packets_sent++;
    rte_pktmbuf_free(mbufs[i]);
  }
  return num_mbufs;
}

// One-section C-Plane message of section_type and direction dir on wire eAxC eaxc, for target_sym, with udCompMeth
// ud_comp_meth in its udCompHdr
static void send_cplane_on_eaxc_comp(void *ctx, uint16_t eaxc, int section_type, int dir, uint64_t target_sym, int ud_comp_meth)
{
  const int num_symbols_per_frame = 10 * 2 * 14;
  const int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  struct rte_mbuf *mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(mbuf, sizeof(*ecpri));
  ecpri->ecpri_xtc_id = rte_cpu_to_be_16(eaxc);
  const bool prach = section_type == XRAN_CP_SECTIONTYPE_3;
  const size_t hdr_len = prach ? sizeof(struct xran_cp_radioapp_section3_header) : sizeof(struct xran_cp_radioapp_section1_header);
  struct xran_cp_radioapp_common_header *cmn = (struct xran_cp_radioapp_common_header *)rte_pktmbuf_append(mbuf, hdr_len);
  memset(cmn, 0, hdr_len);
  cmn->field.dataDirection = dir;
  cmn->field.payloadVer = XRAN_PAYLOAD_VER;
  cmn->field.frameId = (target_sym / num_symbols_per_frame) % 256;
  cmn->field.subframeId = slot_in_frame / 2;
  cmn->field.slotId = slot_in_frame % 2;
  cmn->field.startSymbolId = target_sym % 14;
  cmn->field.filterIndex = prach ? XRAN_FILTERINDEX_PRACH_012 : 0;
  cmn->numOfSections = 1;
  cmn->sectionType = section_type;
  cmn->field.all_bits = rte_cpu_to_be_32(cmn->field.all_bits);
  if (prach)
    ((struct xran_cp_radioapp_section3_header *)cmn)->udComp.udCompMeth = ud_comp_meth;
  else
    ((struct xran_cp_radioapp_section1_header *)cmn)->udComp.udCompMeth = ud_comp_meth;
  if (prach) {
    struct xran_cp_radioapp_section3 *sec = (struct xran_cp_radioapp_section3 *)rte_pktmbuf_append(mbuf, sizeof(*sec));
    memset(sec, 0, sizeof(*sec));
    sec->hdr.u.s3.numSymbol = 1;
    sec->hdr.u1.common.numPrbc = 20;
    xran_swap_be64_inplace(sec);
  } else {
    struct xran_cp_radioapp_section1 *sec = (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(mbuf, sizeof(*sec));
    memset(sec, 0, sizeof(*sec));
    sec->hdr.u.s1.numSymbol = 1;
    sec->hdr.u1.common.numPrbc = 20;
    xran_swap_be64_inplace(sec);
  }
  handle_cplane_packet(ctx, mbuf);
}

static void send_cplane_on_eaxc(void *ctx, uint16_t eaxc, int section_type, int dir, uint64_t target_sym)
{
  send_cplane_on_eaxc_comp(ctx, eaxc, section_type, dir, target_sym, FH_COMP_NONE);
}

// The UL U-Plane carries the eAxC of its C-Plane whole, DU_Port_ID and BandSector_ID too (CUS 5.1.3.2.7)
void test_ul_eaxc_du_port(void)
{
  printf("Testing UL U-Plane eAxC DU_Port_ID...\n");
  void *ctx = init_packet_processor(1,
                                    100,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf_eaxc,
                                    NULL,
                                    1500,
                                    ru_ports(1),
                                    FH_COMP_NONE,
                                    TEST_PRACH_KBAR);
  assert(ctx != NULL);
  // Pattern: 5 slots, 2 DL, 2 UL. Symbols 0-27 DL, 42-69 UL.
  const uint64_t cur_sym = 1030;
  handle_absolute_symbol_tick(ctx, cur_sym);
  const uint64_t target_sym = cur_sym + 5;

  // PUSCH on DU port 1, band sector 2, RU port 3
  g_packets_sent = 0;
  send_cplane_on_eaxc(ctx, 0x1203, XRAN_CP_SECTIONTYPE_1, XRAN_DIR_UL, target_sym);
  ul_job_t job;
  assert(poll_ul_job(ctx, &job) == 0);
  assert(job.antenna_id == 3 && job.eaxc == 0x1203);
  uint32_t iq[100 * 12] = {0};
  write_ul_iq(ctx, iq, target_sym % 14, &job);
  assert(g_packets_sent == 1 && g_last_eaxc == 0x1203);

  // PRACH on DU port 2, RU port 1 (prach_eaxc_offset 1: stream 0)
  send_cplane_on_eaxc(ctx, 0x2001, XRAN_CP_SECTIONTYPE_3, XRAN_DIR_UL, target_sym);
  uint32_t *txdataF[1] = {iq};
  const int slot_in_frame = (target_sym % (10 * 2 * 14)) / 14;
  write_prach_iq(ctx, txdataF, 1, (target_sym / (10 * 2 * 14)) % 1024, slot_in_frame, target_sym % 14);
  assert(g_packets_sent == 2 && g_last_eaxc == 0x2001);

  cleanup_packet_processor(ctx);
  printf("UL U-Plane eAxC DU_Port_ID passed!\n");
}

// The RU port layout compares only the RU port bits, and PRACH starts at prach_eaxc_offset
void test_eaxc_ru_port_lists(void)
{
  printf("Testing the RU port eAxC layout...\n");
  static oru_eaxc_map_t map;
  oru_eaxc_lists_t lists = oru_eaxc_ru_port_lists(2);
  oru_eaxc_map_init(&map, &lists);
  oru_flow_t flow = oru_eaxc_classify(&map, false, false, 0x1203);
  assert(flow.kind == ORU_EAXC_UL && flow.index == 3 && flow.eaxc == 0x1203);
  flow = oru_eaxc_classify(&map, false, true, 0x000F);
  assert(flow.kind == ORU_EAXC_DL && flow.index == 15);
  assert(oru_eaxc_classify(&map, true, false, 0x0003).index == 1);
  assert(oru_eaxc_classify(&map, true, false, 0x0001).index == -1);
  assert(oru_eaxc_index(&map, ORU_EAXC_SRS, 0x0003) == -1);
  printf("RU port eAxC layout passed!\n");
}

// eAxC lists as cuBB mMIMO assigns them: PDSCH and PUSCH on 0..15, PRACH on 16..31, SRS on 32..95 (one per RX
// antenna), compared on all 16 bits
void test_eaxc_lists(void)
{
  printf("Testing eAxC lists...\n");
  oru_eaxc_lists_t lists = {.key_mask = 0xFFFF, .num = {16, 16, 16, ORU_MAX_SRS_EAXC}};
  for (int i = 0; i < 16; i++) {
    lists.id[ORU_EAXC_DL][i] = i;
    lists.id[ORU_EAXC_UL][i] = i;
    lists.id[ORU_EAXC_PRACH][i] = 16 + i;
  }
  for (int i = 0; i < ORU_MAX_SRS_EAXC; i++)
    lists.id[ORU_EAXC_SRS][i] = 32 + i;
  void *ctx = init_packet_processor(1,
                                    100,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf_eaxc,
                                    NULL,
                                    1500,
                                    &lists,
                                    FH_COMP_NONE,
                                    TEST_PRACH_KBAR);
  assert(ctx != NULL);
  // Pattern: 5 slots, 2 DL, 2 UL. Symbols 0-27 DL, 42-69 UL.
  const uint64_t cur_sym = 1030;
  handle_absolute_symbol_tick(ctx, cur_sym);
  const uint64_t target_sym = cur_sym + 5;
  const int slot_in_frame = (target_sym % (10 * 2 * 14)) / 14;
  oru_packet_processor_stats_t stats;

  // PUSCH on eAxC 15 is UL stream 15, and its U-Plane goes out on eAxC 15
  g_packets_sent = 0;
  send_cplane_on_eaxc(ctx, 15, XRAN_CP_SECTIONTYPE_1, XRAN_DIR_UL, target_sym);
  ul_job_t job;
  assert(poll_ul_job(ctx, &job) == 0);
  assert(job.antenna_id == 15 && job.eaxc == 15);
  static uint32_t iq[2][100 * 12];
  write_ul_iq(ctx, iq[0], target_sym % 14, &job);
  assert(g_packets_sent == 1 && g_last_eaxc == 15);

  // PRACH on eAxC 17 is PRACH stream 1, and its U-Plane goes out on eAxC 17
  send_cplane_on_eaxc(ctx, 17, XRAN_CP_SECTIONTYPE_3, XRAN_DIR_UL, target_sym);
  assert(get_prach_beam_id(ctx, slot_in_frame, 1, target_sym % 14) == 0);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, target_sym % 14) == -1);
  uint32_t *txdataF[2] = {iq[0], iq[1]};
  write_prach_iq(ctx, txdataF, 2, (target_sym / (10 * 2 * 14)) % 1024, slot_in_frame, target_sym % 14);
  assert(g_packets_sent == 2 && g_last_eaxc == 17);

  // SRS on eAxC 95 is RX antenna 63, beyond the 16 UL streams, and its U-Plane goes out on eAxC 95
  send_cplane_on_eaxc(ctx, 95, XRAN_CP_SECTIONTYPE_1, XRAN_DIR_UL, target_sym);
  assert(poll_ul_job(ctx, &job) == 0);
  assert(job.srs && job.antenna_id == 63 && job.eaxc == 95);
  write_ul_iq(ctx, iq[0], target_sym % 14, &job);
  assert(g_packets_sent == 3 && g_last_eaxc == 95);

  // Not in the list of their flow: UL on a PRACH eAxC, PRACH on a UL eAxC, DL with other DU_Port_ID bits, DL on an SRS
  // eAxC
  send_cplane_on_eaxc(ctx, 16, XRAN_CP_SECTIONTYPE_1, XRAN_DIR_UL, target_sym);
  assert(poll_ul_job(ctx, &job) != 0);
  send_cplane_on_eaxc(ctx, 1, XRAN_CP_SECTIONTYPE_3, XRAN_DIR_UL, target_sym);
  const uint64_t dl_sym = 1050; // first DL symbol of the next pattern
  handle_absolute_symbol_tick(ctx, dl_sym - 7);
  send_cplane_on_eaxc(ctx, 0x100F, XRAN_CP_SECTIONTYPE_1, XRAN_DIR_DL, dl_sym);
  send_cplane_on_eaxc(ctx, 32, XRAN_CP_SECTIONTYPE_1, XRAN_DIR_DL, dl_sym);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.invalid_eaxc_id == 4 && stats.cplane_received_srs == 1);
  // A DL eAxC of the list is taken
  send_cplane_on_eaxc(ctx, 15, XRAN_CP_SECTIONTYPE_1, XRAN_DIR_DL, dl_sym);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.invalid_eaxc_id == 4 && stats.dl_tdd_mismatch == 0 && stats.cplane_err_late == 0 && stats.cplane_err_early == 0);

  cleanup_packet_processor(ctx);
  printf("eAxC lists passed!\n");
}

static uint8_t g_last_pkt[9600];
static uint32_t g_last_pkt_len;

static int test_send_mbuf_copy(void *io_controller, struct rte_mbuf **mbufs, uint32_t num_mbufs)
{
  for (uint32_t i = 0; i < num_mbufs; i++) {
    g_last_pkt_len = rte_pktmbuf_pkt_len(mbufs[i]);
    assert(g_last_pkt_len <= sizeof(g_last_pkt));
    memcpy(g_last_pkt, rte_pktmbuf_mtod(mbufs[i], uint8_t *), g_last_pkt_len);
    g_packets_sent++;
    rte_pktmbuf_free(mbufs[i]);
  }
  return (int)num_mbufs;
}

// Static UL compression as cuBB uses it: the C-Plane udCompHdr is 0, the U-Plane is BFP9 with no udCompHdr
void test_ul_static_compression(void)
{
  printf("Testing static UL compression...\n");
  void *ctx = init_packet_processor(1,
                                    100,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf_copy,
                                    NULL,
                                    9000,
                                    ru_ports(1),
                                    FH_COMP_BFP,
                                    TEST_PRACH_KBAR);
  assert(ctx != NULL);
  // The C-Plane udCompHdr is 0, as cuBB sends it: the static widths apply. PRACH has its own width.
  set_static_compression(ctx, 9, 8);
  // Pattern: 5 slots, 2 DL, 2 UL. Symbols 0-27 DL, 42-69 UL.
  const uint64_t cur_sym = 1030;
  handle_absolute_symbol_tick(ctx, cur_sym);
  const uint64_t target_sym = cur_sym + 5;
  const size_t hdr_len = sizeof(struct xran_ecpri_hdr) + sizeof(struct radio_app_common_hdr) + sizeof(struct data_section_hdr);

  // PUSCH: 20 PRBs, values below 2^8 so that BFP9 keeps them exactly
  g_packets_sent = 0;
  send_cplane_on_eaxc(ctx, 0, XRAN_CP_SECTIONTYPE_1, XRAN_DIR_UL, target_sym);
  ul_job_t job;
  assert(poll_ul_job(ctx, &job) == 0);
  assert(job.response_payload.comp_method == FH_COMP_BFP && job.response_payload.iq_width == 9);
  static int16_t iq[100 * 12 * 2];
  for (int i = 0; i < 20 * 12 * 2; i++)
    iq[i] = (int16_t)((i % 251) - 125);
  write_ul_iq(ctx, (uint32_t *)iq, target_sym % 14, &job);
  assert(g_packets_sent == 1);
  assert(g_last_pkt_len == hdr_len + 20 * FH_COMP_PRB_BYTES(9));
  const struct xran_ecpri_hdr *ecpri = (const struct xran_ecpri_hdr *)g_last_pkt;
  assert(rte_be_to_cpu_16(ecpri->cmnhdr.bits.ecpri_payl_size) == g_last_pkt_len - 4);
  static int16_t out[20 * 12 * 2];
  fh_decompress_prbs(FH_COMP_BFP, 9, 20, (const int8_t *)g_last_pkt + hdr_len, out);
  assert(memcmp(out, iq, sizeof(out)) == 0);

  // PRACH on RU port 1 (prach_eaxc_offset 1): 12 BFP8 PRBs with no udCompHdr
  send_cplane_on_eaxc(ctx, 1, XRAN_CP_SECTIONTYPE_3, XRAN_DIR_UL, target_sym);
  uint32_t *txdataF[1] = {(uint32_t *)iq};
  const int slot_in_frame = (target_sym % (10 * 2 * 14)) / 14;
  write_prach_iq(ctx, txdataF, 1, (target_sym / (10 * 2 * 14)) % 1024, slot_in_frame, target_sym % 14);
  assert(g_packets_sent == 2);
  assert(g_last_pkt_len == hdr_len + FH_PRACH_NUM_PRBS * FH_COMP_PRB_BYTES(8));

  cleanup_packet_processor(ctx);
  printf("Static UL compression passed!\n");
}

// With dynamic compression, a UL or PRACH C-Plane with an unsupported udCompMeth is dropped; static ignores it
void test_ul_unsupported_comp_meth(void)
{
  printf("Testing unsupported UL udCompMeth...\n");
  void *ctx = init_packet_processor(1,
                                    100,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf_copy,
                                    NULL,
                                    9000,
                                    ru_ports(1),
                                    FH_COMP_BFP,
                                    TEST_PRACH_KBAR);
  assert(ctx != NULL);
  const uint64_t cur_sym = 1030;
  handle_absolute_symbol_tick(ctx, cur_sym);
  const uint64_t target_sym = cur_sym + 5;
  const int bad_meth = FH_COMP_ULAW + 1;
  ul_job_t job;
  oru_packet_processor_stats_t stats;

  send_cplane_on_eaxc_comp(ctx, 0, XRAN_CP_SECTIONTYPE_1, XRAN_DIR_UL, target_sym, bad_meth);
  assert(poll_ul_job(ctx, &job) != 0);
  g_packets_sent = 0;
  send_cplane_on_eaxc_comp(ctx, 1, XRAN_CP_SECTIONTYPE_3, XRAN_DIR_UL, target_sym, bad_meth);
  uint32_t *txdataF[1] = {(uint32_t *)g_last_pkt};
  const int slot_in_frame = (target_sym % (10 * 2 * 14)) / 14;
  write_prach_iq(ctx, txdataF, 1, (target_sym / (10 * 2 * 14)) % 1024, slot_in_frame, target_sym % 14);
  assert(g_packets_sent == 0);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_comp_meth == 2 && stats.cplane_err_hdr == 0);

  send_cplane_on_eaxc_comp(ctx, 0, XRAN_CP_SECTIONTYPE_1, XRAN_DIR_UL, target_sym, FH_COMP_BFP);
  assert(poll_ul_job(ctx, &job) == 0 && job.response_payload.comp_method == FH_COMP_BFP);

  set_static_compression(ctx, 9, 0);
  send_cplane_on_eaxc_comp(ctx, 0, XRAN_CP_SECTIONTYPE_1, XRAN_DIR_UL, target_sym + 1, bad_meth);
  assert(poll_ul_job(ctx, &job) == 0 && job.response_payload.comp_method == FH_COMP_BFP);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_comp_meth == 2 && stats.cplane_err_hdr == 0);

  cleanup_packet_processor(ctx);
  printf("Unsupported UL udCompMeth passed!\n");
}

void test_prach_generation(int prach_eaxc_offset, bool check_sequence)
{
  printf("Testing PRACH generation...\n");
  int mu = 1;
  int num_prb = 100;
  uint8_t expected_sequence[16] = {0};
  g_packets_sent = 0;
  void *ctx = init_packet_processor(mu,
                                    num_prb,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    check_sequence ? test_send_mbuf_sequence : test_send_mbuf_prach,
                                    expected_sequence,
                                    1500,
                                    ru_ports(prach_eaxc_offset),
                                    FH_COMP_NONE,
                                    TEST_PRACH_KBAR);
  assert(ctx != NULL);

  // Pattern: 5 slots, 2 DL, 2 UL. Symbols 0-27 DL, 42-69 UL.
  uint64_t current_sym = 1030; // 1030 % 70 = 50 (UL)
  handle_absolute_symbol_tick(ctx, current_sym);

  uint64_t target_sym = current_sym + 5; // 1035 % 70 = 55 (UL)
  int slots_per_subframe = 1 << mu;
  int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  int frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  int subframeId = slot_in_frame / slots_per_subframe;
  int slotId = slot_in_frame % slots_per_subframe;
  int startSymbolId = target_sym % 14;

  // 1. Send PRACH C-plane for 20 PRBs using section type 3
  struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, prach_eaxc_offset);

  struct xran_cp_radioapp_section3_header *apphdr =
      (struct xran_cp_radioapp_section3_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section3_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_UL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
  apphdr->cmnhdr.field.frameId = frameId;
  apphdr->cmnhdr.field.subframeId = subframeId;
  apphdr->cmnhdr.field.slotId = slotId;
  apphdr->cmnhdr.field.startSymbolId = startSymbolId;
  apphdr->cmnhdr.field.filterIndex = XRAN_FILTERINDEX_PRACH_012;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_3;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

  struct xran_cp_radioapp_section3 *sec =
      (struct xran_cp_radioapp_section3 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section3));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s3.numSymbol = 4;
  sec->hdr.u1.common.numPrbc = 20;
  sec->hdr.u1.common.startPrbc = 0;
  sec->hdr.u1.common.sectionId = 123;
  sec->hdr.u.s3.beamId = 5;
  xran_swap_be64_inplace(sec);

  handle_cplane_packet(ctx, c_mbuf);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, startSymbolId) == 5); // section type 3 beamId carried to the job
  assert(get_prach_beam_id(ctx, slot_in_frame, 1, startSymbolId) == -1); // no C-Plane for this stream

  // 2. Call write_prach_iq for each of the 4 symbols
  uint32_t *txdataF[1];
  uint32_t iq_input[100 * 12];
  memset(iq_input, 0, sizeof(iq_input));
  uint16_t *iq_raw = (uint16_t *)iq_input;
  for (int i = 0; i < 139 * 2; i++)
    iq_raw[i] = i + 1;
  txdataF[0] = iq_input;

  for (int i = 0; i < 4; i++) {
    write_prach_iq(ctx, txdataF, 1, frameId, slot_in_frame, startSymbolId + i);
  }

  // Expect 4 packets to be sent
  assert(g_packets_sent == 4);

  // Attempting to write a 5th symbol should not send a packet, as the job should be deactivated
  write_prach_iq(ctx, txdataF, 1, frameId, slot_in_frame, startSymbolId + 4);
  assert(g_packets_sent == 4);

  if (check_sequence) {
    // Interleave both channel types, including an overlapping PUSCH antenna and sequence wrap.
    ul_job_t job = {.frame = frameId, .slot_in_frame = slot_in_frame, .symbol = startSymbolId, .num_symbols = 1, .num_prb = 1};
    for (int i = 0; i < 300; i++) {
      for (int antenna = 0; antenna < 2; antenna++) {
        job.antenna_id = antenna;
        job.eaxc = antenna;
        write_ul_iq(ctx, iq_input, startSymbolId, &job);
      }
      write_prach_iq(ctx, txdataF, 1, frameId, slot_in_frame, startSymbolId);
    }
    assert(g_packets_sent == 4 + 300 * 3);

    // Packets the transmitter does not accept are counted as dropped, not as sent.
    oru_packet_processor_stats_t stats;
    get_packet_processor_stats(ctx, &stats);
    assert(stats.total_uplane_sent == 4 + 300 * 3);
    assert(stats.uplane_tx_dropped == 0);
    g_reject_every_other_send = true;
    for (int i = 0; i < 10; i++) {
      for (int antenna = 0; antenna < 2; antenna++) {
        job.antenna_id = antenna;
        write_ul_iq(ctx, iq_input, startSymbolId, &job);
      }
      write_prach_iq(ctx, txdataF, 1, frameId, slot_in_frame, startSymbolId);
    }
    g_reject_every_other_send = false;
    get_packet_processor_stats(ctx, &stats);
    assert(stats.total_uplane_sent + stats.uplane_tx_dropped == 4 + 310 * 3);
    assert(stats.uplane_tx_dropped == 15);
  }

  // A one-PRB section cannot hold the active sequence and must not emit a packet.
  struct rte_mbuf *short_mbuf = rte_pktmbuf_alloc(mp);
  assert(short_mbuf != NULL);
  ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(short_mbuf, sizeof(*ecpri));
  assert(ecpri != NULL);
  memset(ecpri, 0, sizeof(*ecpri));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, prach_eaxc_offset);
  apphdr = (struct xran_cp_radioapp_section3_header *)rte_pktmbuf_append(short_mbuf, sizeof(*apphdr));
  assert(apphdr != NULL);
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_UL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
  apphdr->cmnhdr.field.frameId = frameId;
  apphdr->cmnhdr.field.subframeId = subframeId;
  apphdr->cmnhdr.field.slotId = slotId;
  apphdr->cmnhdr.field.startSymbolId = startSymbolId - 1;
  apphdr->cmnhdr.field.filterIndex = XRAN_FILTERINDEX_PRACH_012;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_3;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);
  sec = (struct xran_cp_radioapp_section3 *)rte_pktmbuf_append(short_mbuf, sizeof(*sec));
  assert(sec != NULL);
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s3.numSymbol = 1;
  sec->hdr.u1.common.numPrbc = 1;
  xran_swap_be64_inplace(sec);
  handle_cplane_packet(ctx, short_mbuf);
  const int sent_before_short = g_packets_sent;
  unsigned available = rte_mempool_avail_count(mp);
  write_prach_iq(ctx, txdataF, 1, frameId, slot_in_frame, startSymbolId - 1);
  assert(g_packets_sent == sent_before_short);
  assert(rte_mempool_avail_count(mp) == available);

  cleanup_packet_processor(ctx);
  printf("PRACH generation passed!\n");
}

void test_hyper_frame_calculation()
{
  printf("Testing hyper-frame calculation...\n");
  int mu = 1; // 30kHz
  int slots_per_subframe = 1 << mu;
  void *ctx = init_packet_processor(mu,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  int num_symbols_per_frame = 10 * slots_per_subframe * 14; // 280

  // One hyper-frame has 1024 frames. So 1024 * 280 = 286720 symbols.
  // Target absolute symbol index: 3 * 286720 + 5 * 280 + 1 * 14 + 7 = 860160 + 1400 + 14 + 7 = 861581.
  uint64_t target_sym = 861581;
  uint64_t current_sym = target_sym - 7;
  handle_absolute_symbol_tick(ctx, current_sym);

  // 1. Send C-plane packet for target_sym
  struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);

  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_DL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;

  apphdr->cmnhdr.field.frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  apphdr->cmnhdr.field.subframeId = slot_in_frame / slots_per_subframe;
  apphdr->cmnhdr.field.slotId = slot_in_frame % slots_per_subframe;
  apphdr->cmnhdr.field.startSymbolId = target_sym % 14;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

  struct xran_cp_radioapp_section1 *sec =
      (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s1.numSymbol = 1;
  sec->hdr.u1.common.numPrbc = 1;
  xran_swap_be64_inplace(sec);

  handle_cplane_packet(ctx, c_mbuf);

  // 2. Send U-plane packet for target_sym
  current_sym += 3;
  handle_absolute_symbol_tick(ctx, current_sym);

  struct rte_mbuf *u_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *u_ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct xran_ecpri_hdr));
  u_ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);

  struct radio_app_common_hdr *u_app =
      (struct radio_app_common_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct radio_app_common_hdr));
  u_app->frame_id = (target_sym / num_symbols_per_frame) % 256;
  u_app->sf_slot_sym.subframe_id = slot_in_frame / slots_per_subframe;
  u_app->sf_slot_sym.slot_id = slot_in_frame % slots_per_subframe;
  u_app->sf_slot_sym.symb_id = target_sym % 14;
  u_app->sf_slot_sym.value = rte_cpu_to_be_16(u_app->sf_slot_sym.value);

  struct data_section_hdr *u_data = (struct data_section_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct data_section_hdr));
  u_data->fields.num_prbu = 1;
  u_data->fields.start_prbu = 0;
  u_data->fields.sect_id = 0;
  u_data->fields.all_bits = rte_cpu_to_be_32(u_data->fields.all_bits);

  // IQ Data
  uint16_t *iq = (uint16_t *)rte_pktmbuf_append(u_mbuf, 1 * 12 * 4);
  assert(iq != NULL);
  iq[0] = 0xAAAA;

  handle_uplane_packet(ctx, u_mbuf);

  // 3. Advance to trigger window expiry and job completion
  current_sym += 10;
  handle_absolute_symbol_tick(ctx, current_sym);

  uint32_t *txdataF[1] = {0};
  uint32_t output_iq[273 * 12] = {0};
  txdataF[0] = output_iq;

  int frame, slot, symbol;
  uint64_t hyper_frame = 0xFFFFFFFF;
  dl_iq_stream_t dl_streams[MAX_DL_FRAGMENTS_PER_SYMBOL];
  uint32_t dl_iq_arena[DL_IQ_ARENA_PRBS(273) * 12];
  do {
    int n = read_dl_iq_streams(ctx, dl_streams, dl_iq_arena, MAX_DL_FRAGMENTS_PER_SYMBOL, &hyper_frame, &frame, &slot, &symbol);
    test_assemble_streams(txdataF, 1, 273, dl_streams, n, NULL);
  } while (!(frame == (target_sym / num_symbols_per_frame) % 1024 && slot == slot_in_frame && symbol == target_sym % 14));

  assert(hyper_frame == 3);
  assert(frame == 5);
  assert(slot == 1);
  assert(symbol == 7);

  cleanup_packet_processor(ctx);
  printf("Hyper-frame calculation test passed!\n");
}

// static_comp: BFP9 as a static M-Plane setting (cuBB dl_iq_data_fmt), with no udCompHdr in the U-Plane
void test_dl_bfp_decompression(bool static_comp)
{
  printf("Testing DL BFP decompression%s...\n", static_comp ? " (static)" : "");
  int mu = 1;
  int slots_per_subframe = 1 << mu;
  const int n_prb = 1;
  const int iq_bits = 9;

  int16_t src_iq[FH_VALS_PER_PRB];
  for (int i = 0; i < FH_VALS_PER_PRB; i += 2) {
    src_iq[i] = 100;
    src_iq[i + 1] = -200;
  }
  int8_t pre_compressed[FH_COMP_PRB_BYTES(iq_bits)];
  fh_compress_prbs(FH_COMP_BFP, iq_bits, n_prb, src_iq, pre_compressed);

  void *ctx = init_packet_processor(mu,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_BFP,
                                    0);
  assert(ctx != NULL);
  set_static_compression(ctx, static_comp ? iq_bits : 0, 0);

  uint64_t current_sym = 1000;
  handle_absolute_symbol_tick(ctx, current_sym);
  uint64_t target_sym = current_sym + 7;

  int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;

  // DL C-plane
  struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);
  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(*apphdr));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_DL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
  apphdr->cmnhdr.field.frameId = (target_sym / num_symbols_per_frame) % 256;
  apphdr->cmnhdr.field.subframeId = slot_in_frame / slots_per_subframe;
  apphdr->cmnhdr.field.slotId = slot_in_frame % slots_per_subframe;
  apphdr->cmnhdr.field.startSymbolId = target_sym % 14;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);
  struct xran_cp_radioapp_section1 *sec =
      (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(*sec));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s1.numSymbol = 1;
  sec->hdr.u1.common.numPrbc = n_prb;
  xran_swap_be64_inplace(sec);
  handle_cplane_packet(ctx, c_mbuf);

  current_sym += 3;
  handle_absolute_symbol_tick(ctx, current_sym);

  // DL U-plane with BFP compression header + pre-compressed payload
  struct rte_mbuf *u_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *u_ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct xran_ecpri_hdr));
  u_ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);
  struct radio_app_common_hdr *u_app =
      (struct radio_app_common_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct radio_app_common_hdr));
  u_app->frame_id = (target_sym / num_symbols_per_frame) % 256;
  u_app->sf_slot_sym.subframe_id = slot_in_frame / slots_per_subframe;
  u_app->sf_slot_sym.slot_id = slot_in_frame % slots_per_subframe;
  u_app->sf_slot_sym.symb_id = target_sym % 14;
  u_app->sf_slot_sym.value = rte_cpu_to_be_16(u_app->sf_slot_sym.value);
  struct data_section_hdr *u_data = (struct data_section_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct data_section_hdr));
  u_data->fields.num_prbu = n_prb;
  u_data->fields.start_prbu = 0;
  u_data->fields.sect_id = 0;
  u_data->fields.all_bits = rte_cpu_to_be_32(u_data->fields.all_bits);
  if (!static_comp) {
    struct data_section_compression_hdr *comp_hdr =
        (struct data_section_compression_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct data_section_compression_hdr));
    memset(comp_hdr, 0, sizeof(*comp_hdr));
    comp_hdr->ud_comp_hdr.ud_comp_meth = FH_COMP_BFP;
    comp_hdr->ud_comp_hdr.ud_iq_width = XRAN_CONVERT_IQWIDTH(iq_bits);
  }
  int8_t *payload = (int8_t *)rte_pktmbuf_append(u_mbuf, FH_COMP_PRB_BYTES(iq_bits) * n_prb);
  assert(payload != NULL);
  memcpy(payload, pre_compressed, FH_COMP_PRB_BYTES(iq_bits) * n_prb);

  handle_uplane_packet(ctx, u_mbuf);

  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.uplane_err_early == 0);
  assert(stats.uplane_err_late == 0);
  assert(stats.uplane_err_short_payload == 0);

  current_sym += 10;
  handle_absolute_symbol_tick(ctx, current_sym);

  uint32_t *txdataF[4] = {0};
  uint32_t output_iq[273 * 12] = {0};
  txdataF[0] = output_iq;

  int frame, slot, symbol;
  uint64_t hyper_frame;
  uint16_t beam_ids[1];
  dl_iq_stream_t dl_streams[MAX_DL_FRAGMENTS_PER_SYMBOL];
  uint32_t dl_iq_arena[DL_IQ_ARENA_PRBS(273) * 12];
  do {
    int n = read_dl_iq_streams(ctx, dl_streams, dl_iq_arena, MAX_DL_FRAGMENTS_PER_SYMBOL, &hyper_frame, &frame, &slot, &symbol);
    test_assemble_streams(txdataF, 1, 273, dl_streams, n, beam_ids);
  } while (!(frame == (int)((target_sym / num_symbols_per_frame) % 1024) && slot == slot_in_frame && symbol == (int)(target_sym % 14)));

  // I=100, Q=-200 with exponent=0: exact round-trip through BFP
  int16_t *recovered = (int16_t *)output_iq;
  for (int i = 0; i < n_prb * FH_VALS_PER_PRB; i++)
    assert(recovered[i] == src_iq[i]);

  cleanup_packet_processor(ctx);
  printf("DL BFP decompression%s passed!\n", static_comp ? " (static)" : "");
}

void test_ul_bfp_compression(void)
{
  printf("Testing UL BFP compression...\n");
  int mu = 1;
  int slots_per_subframe = 1 << mu;
  const int iq_bits = 9;

  // I=100, Q=-200: exponent=0 means exact round-trip after compress/decompress
  for (int i = 0; i < g_ul_test_num_prb * FH_VALS_PER_PRB; i += 2) {
    g_ul_known_src[i] = 100;
    g_ul_known_src[i + 1] = -200;
  }
  memset(g_ul_recovered_iq, 0, sizeof(g_ul_recovered_iq));

  g_packets_sent = 0;
  void *ctx = init_packet_processor(mu,
                                    100,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf_ul_bfp,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  uint64_t current_sym = 47; // 47 % 70 = 47 (UL)
  handle_absolute_symbol_tick(ctx, current_sym);

  uint64_t target_sym = current_sym + 5; // 52 % 70 = 52 (UL)
  int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  int frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  int subframeId = slot_in_frame / slots_per_subframe;
  int slotId = slot_in_frame % slots_per_subframe;
  int startSymbolId = target_sym % 14;

  // UL C-plane with BFP compression fields
  struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);
  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(*apphdr));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_UL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
  apphdr->cmnhdr.field.frameId = frameId;
  apphdr->cmnhdr.field.subframeId = subframeId;
  apphdr->cmnhdr.field.slotId = slotId;
  apphdr->cmnhdr.field.startSymbolId = startSymbolId;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->udComp.udCompMeth = FH_COMP_BFP;
  apphdr->udComp.udIqWidth = XRAN_CONVERT_IQWIDTH(iq_bits);
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);
  struct xran_cp_radioapp_section1 *sec =
      (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(*sec));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s1.numSymbol = 1;
  sec->hdr.u1.common.numPrbc = g_ul_test_num_prb;
  sec->hdr.u1.common.startPrbc = 0;
  sec->hdr.u1.common.sectionId = 99;
  xran_swap_be64_inplace(sec);
  handle_cplane_packet(ctx, c_mbuf);

  // Poll UL job and verify compression params propagated from C-plane
  ul_job_t job;
  int poll_ret = poll_ul_job(ctx, &job);
  assert(poll_ret == 0);
  assert(job.num_prb == g_ul_test_num_prb);
  assert(job.response_payload.comp_method == FH_COMP_BFP);
  assert(job.response_payload.iq_width == XRAN_CONVERT_IQWIDTH(iq_bits));

  // Build iq_input in OAI format: each uint32 = I(low16) | Q(high16)
  uint32_t iq_input[100 * 12];
  memset(iq_input, 0, sizeof(iq_input));
  for (int i = 0; i < g_ul_test_num_prb * 12; i++) {
    uint16_t I = (uint16_t)g_ul_known_src[i * 2];
    uint16_t Q = (uint16_t)g_ul_known_src[i * 2 + 1];
    iq_input[i] = (uint32_t)I | ((uint32_t)Q << 16);
  }

  write_ul_iq(ctx, iq_input, startSymbolId, &job);

  assert(g_packets_sent == 1);

  // Verify: decompressed IQ in stub matches original (exponent=0 -> exact)
  for (int i = 0; i < g_ul_test_num_prb * FH_VALS_PER_PRB; i++)
    assert(g_ul_recovered_iq[i] == g_ul_known_src[i]);

  cleanup_packet_processor(ctx);
  printf("UL BFP compression passed!\n");
}

void test_large_delay_profile()
{
  printf("Testing large delay profile (up to 10 slots lookahead)...\n");
  int mu = 1; // 30kHz, slot duration = 500 uS, symbol duration = 35.71 uS
  // 10 slots = 140 symbols = 5000 uS.
  // We configure T2a_cp_max = 5000 uS (140 symbols) and T2a_up_max = 5000 uS (140 symbols)
  // Let's set T2a_cp_min = 200 uS, T2a_cp_max = 5000 uS, T2a_up_min = 100 uS, T2a_up_max = 5000 uS.
  void *ctx = init_packet_processor(mu,
                                    273,
                                    200,
                                    5000,
                                    100,
                                    5000,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);

  uint64_t current_sym = 1000;
  handle_absolute_symbol_tick(ctx, current_sym);

  // Target symbol is 135 symbols in the future (within the 10 slots / 140 symbols limit)
  uint64_t target_sym = current_sym + 135;

  // 1. Send C-plane packet for target_sym
  struct rte_mbuf *c_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);

  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_DL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;

  int slots_per_subframe = 1 << mu;
  int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  apphdr->cmnhdr.field.frameId = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  apphdr->cmnhdr.field.subframeId = slot_in_frame / slots_per_subframe;
  apphdr->cmnhdr.field.slotId = slot_in_frame % slots_per_subframe;
  apphdr->cmnhdr.field.startSymbolId = target_sym % 14;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);

  struct xran_cp_radioapp_section1 *sec =
      (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(c_mbuf, sizeof(struct xran_cp_radioapp_section1));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s1.numSymbol = 1;
  sec->hdr.u1.common.numPrbc = 1;
  xran_swap_be64_inplace(sec);

  handle_cplane_packet(ctx, c_mbuf);

  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_early == 0);
  assert(stats.cplane_err_late == 0);
  assert(stats.total_cplane == 1);

  // 2. Send U-plane packet for target_sym
  struct rte_mbuf *u_mbuf = rte_pktmbuf_alloc(mp);
  struct xran_ecpri_hdr *u_ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct xran_ecpri_hdr));
  u_ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);

  struct radio_app_common_hdr *u_app =
      (struct radio_app_common_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct radio_app_common_hdr));
  u_app->frame_id = (target_sym / num_symbols_per_frame) % 256;
  u_app->sf_slot_sym.subframe_id = slot_in_frame / slots_per_subframe;
  u_app->sf_slot_sym.slot_id = slot_in_frame % slots_per_subframe;
  u_app->sf_slot_sym.symb_id = target_sym % 14;
  u_app->sf_slot_sym.value = rte_cpu_to_be_16(u_app->sf_slot_sym.value);

  struct data_section_hdr *u_data = (struct data_section_hdr *)rte_pktmbuf_append(u_mbuf, sizeof(struct data_section_hdr));
  u_data->fields.num_prbu = 1;
  u_data->fields.start_prbu = 0;
  u_data->fields.sect_id = 0;
  u_data->fields.all_bits = rte_cpu_to_be_32(u_data->fields.all_bits);

  // IQ Data
  uint16_t *iq = (uint16_t *)rte_pktmbuf_append(u_mbuf, 1 * 12 * 4);
  assert(iq != NULL);
  iq[0] = 0x1111;

  handle_uplane_packet(ctx, u_mbuf);

  get_packet_processor_stats(ctx, &stats);
  assert(stats.uplane_err_early == 0);
  assert(stats.uplane_err_late == 0);

  // 3. Advance to trigger window expiry and job completion
  current_sym = target_sym;
  handle_absolute_symbol_tick(ctx, current_sym);

  uint32_t *txdataF[1] = {0};
  uint32_t output_iq[273 * 12] = {0};
  txdataF[0] = output_iq;

  int frame, slot, symbol;
  uint64_t hyper_frame = 0;
  uint16_t beam_ids[1];
  dl_iq_stream_t dl_streams[MAX_DL_FRAGMENTS_PER_SYMBOL];
  uint32_t dl_iq_arena[DL_IQ_ARENA_PRBS(273) * 12];
  do {
    int n = read_dl_iq_streams(ctx, dl_streams, dl_iq_arena, MAX_DL_FRAGMENTS_PER_SYMBOL, &hyper_frame, &frame, &slot, &symbol);
    test_assemble_streams(txdataF, 1, 273, dl_streams, n, beam_ids);
  } while (!(frame == (target_sym / num_symbols_per_frame) % 1024 && slot == slot_in_frame && symbol == target_sym % 14));

  uint16_t *out_iq = (uint16_t *)output_iq;
  assert(out_iq[0] == 0x1111);

  cleanup_packet_processor(ctx);
  printf("Large delay profile test passed!\n");
}

// Sends a DL section-1 C-plane packet for num_prbc PRBs (0 = all) with the given raw extension bytes appended
// after the section. It targets DL symbol 1006, inside the C-Plane window of the extension tests (numerology 1, now is
// symbol 1000, T2a 200-400 us = 5-11 symbols): an out-of-window message is dropped before its extensions are parsed.
static void send_cplane_with_ext(void *ctx, int num_prbc, const uint8_t *ext, size_t ext_len)
{
  const uint64_t sym = 1006;
  const int num_symbols_per_frame = 10 * 2 * 14;
  const int slot_in_frame = (sym % num_symbols_per_frame) / 14;
  struct rte_mbuf *mbuf = rte_pktmbuf_alloc(mp);
  assert(mbuf != NULL);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);
  ecpri->ecpri_seq_id.bits.seq_id = 1;
  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(mbuf, sizeof(struct xran_cp_radioapp_section1_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_DL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
  apphdr->cmnhdr.field.frameId = (sym / num_symbols_per_frame) % 256;
  apphdr->cmnhdr.field.subframeId = slot_in_frame / 2;
  apphdr->cmnhdr.field.slotId = slot_in_frame % 2;
  apphdr->cmnhdr.field.startSymbolId = sym % 14;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);
  struct xran_cp_radioapp_section1 *sec =
      (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(mbuf, sizeof(struct xran_cp_radioapp_section1));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u.s1.numSymbol = 1;
  sec->hdr.u.s1.ef = 1;
  sec->hdr.u1.common.numPrbc = num_prbc;
  xran_swap_be64_inplace(sec);
  if (ext_len > 0) {
    uint8_t *dst = (uint8_t *)rte_pktmbuf_append(mbuf, ext_len);
    assert(dst != NULL);
    memcpy(dst, ext, ext_len);
  }
  handle_cplane_packet(ctx, mbuf);
}

void test_cplane_section_extension_1(void)
{
  printf("Testing C-Plane section extension parsing...\n");
  void *ctx = init_packet_processor(1,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);
  handle_absolute_symbol_tick(ctx, 1000);
  set_num_bf_weights(ctx, 2);

  // ext1, BFP 8-bit, exponent 0, 2 weights: 3 hdr + 1 param + 4 IQ bytes = 2 words, no padding
  const uint8_t ext1[] = {XRAN_CP_SECTIONEXTCMD_1, 2, 0x81, 0x00, 4, (uint8_t)-4, 100, (uint8_t)-100};
  oru_packet_processor_stats_t stats;

  send_cplane_with_ext(ctx, 0, ext1, sizeof(ext1));
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext1_received == 1 && stats.cplane_err_sect_ext1 == 0);

  // Unsupported extension (ef=1, 1 word) chained in front of ext1: skipped, ext1 still parsed
  uint8_t chained[4 + sizeof(ext1)] = {0x80 | XRAN_CP_SECTIONEXTCMD_6, 1, 0, 0};
  memcpy(chained + 4, ext1, sizeof(ext1));
  send_cplane_with_ext(ctx, 0, chained, sizeof(chained));
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext1_received == 2 && stats.cplane_err_sect_ext1 == 0);

  // ext1 carrying fewer weights than configured
  set_num_bf_weights(ctx, 4);
  send_cplane_with_ext(ctx, 0, ext1, sizeof(ext1));
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext1_received == 3 && stats.cplane_err_sect_ext1 == 1);

  // num_bf_weights = 0: ext1 counted but not decoded
  set_num_bf_weights(ctx, 0);
  send_cplane_with_ext(ctx, 0, ext1, sizeof(ext1));
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext1_received == 4 && stats.cplane_err_sect_ext1 == 1);

  // extLen = 0 and extLen past the end of the packet: counted as ext1 errors
  const uint8_t zero_len[] = {XRAN_CP_SECTIONEXTCMD_1, 0, 0x81, 0x00};
  send_cplane_with_ext(ctx, 0, zero_len, sizeof(zero_len));
  // extLen past the end of the packet
  const uint8_t overrun[] = {XRAN_CP_SECTIONEXTCMD_1, 3, 0x81, 0x00, 4, (uint8_t)-4, 100, (uint8_t)-100};
  send_cplane_with_ext(ctx, 0, overrun, sizeof(overrun));
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_sect_ext1 == 3);
  // Chain errors, not ext1 errors: ef set on the section but no extension present, and the last extension claiming
  // another one follows
  assert(stats.cplane_err_sect_ext_chain == 0);
  send_cplane_with_ext(ctx, 0, NULL, 0);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_sect_ext_chain == 1 && stats.cplane_err_sect_ext1 == 3);
  // Last extension claims another one follows
  uint8_t dangling[sizeof(ext1)];
  memcpy(dangling, ext1, sizeof(ext1));
  dangling[0] |= 0x80;
  send_cplane_with_ext(ctx, 0, dangling, sizeof(dangling));
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext1_received == 5 && stats.cplane_err_sect_ext1 == 3 && stats.cplane_err_sect_ext11 == 0);
  assert(stats.cplane_err_sect_ext_chain == 2);

  cleanup_packet_processor(ctx);
  printf("C-Plane section extension parsing passed!\n");
}

// No extension sent through the test mempool (10000-byte data room) can be larger
#define EXT11_TEST_BUF_SIZE 10000

// Builds an uncompressed 16-bit ext11 (or beamIds only if disable_bfws) for n_bundles bundles of n_weights weights,
// beamId 100 + b and weights (b, -w) into a buffer of EXT11_TEST_BUF_SIZE bytes. Returns the padded length.
static size_t build_ext11(uint8_t *buf, bool ef, bool disable_bfws, int num_bund_prb, int n_bundles, int n_weights)
{
  size_t len = 5;
  assert(6 + (size_t)n_bundles * (2 + 4 * (disable_bfws ? 0 : n_weights)) + 3 <= EXT11_TEST_BUF_SIZE);
  memset(buf, 0, EXT11_TEST_BUF_SIZE);
  buf[0] = (ef ? 0x80 : 0) | XRAN_CP_SECTIONEXTCMD_11;
  buf[3] = (disable_bfws ? 0x80 : 0) | 0x40; // RAD = 1
  buf[4] = num_bund_prb;
  if (!disable_bfws)
    buf[len++] = 0; // bfwIqWidth 16, bfwCompMeth NONE
  for (int b = 0; b < n_bundles; b++) {
    buf[len++] = 0;
    buf[len++] = 100 + b;
    for (int w = 0; w < n_weights && !disable_bfws; w++) {
      buf[len++] = 0;
      buf[len++] = b;
      buf[len++] = 0xFF;
      buf[len++] = (uint8_t)-w;
    }
  }
  len = (len + 3) & ~(size_t)3;
  buf[1] = (len / 4) >> 8;
  buf[2] = (len / 4) & 0xFF;
  return len;
}

void test_cplane_section_extension_11(void)
{
  printf("Testing C-Plane section extension 11 parsing...\n");
  void *ctx = init_packet_processor(1,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);
  handle_absolute_symbol_tick(ctx, 1000);
  set_num_bf_weights(ctx, 2);
  oru_packet_processor_stats_t stats;
  uint8_t ext[EXT11_TEST_BUF_SIZE];

  // 3 PRBs, 2 per bundle: 2 bundles (the second one an orphan)
  size_t len = build_ext11(ext, false, false, 2, 2, 2);
  send_cplane_with_ext(ctx, 3, ext, len);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 1 && stats.cplane_err_sect_ext11 == 0);

  // numPrbc 0 is all 273 PRBs: 2 bundles of up to 255 PRBs, beamIds only
  len = build_ext11(ext, false, true, 255, 2, 0);
  send_cplane_with_ext(ctx, 0, ext, len);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 2 && stats.cplane_err_sect_ext11 == 0);

  // extLen above 255 words (110 bundles: 1106 bytes, 277 words) followed by an ext1: the walk must use the
  // 16-bit extLen to find the ext1
  len = build_ext11(ext, true, false, 1, 110, 2);
  assert(ext[1] == 1);
  const uint8_t ext1[] = {XRAN_CP_SECTIONEXTCMD_1, 2, 0x81, 0x00, 4, (uint8_t)-4, 100, (uint8_t)-100};
  memcpy(ext + len, ext1, sizeof(ext1));
  send_cplane_with_ext(ctx, 110, ext, len + sizeof(ext1));
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 3 && stats.cplane_ext1_received == 1);
  assert(stats.cplane_err_sect_ext11 == 0 && stats.cplane_err_sect_ext1 == 0);

  // Bundles for 3 PRBs but the section has 5 (3 bundles expected)
  len = build_ext11(ext, false, false, 2, 2, 2);
  send_cplane_with_ext(ctx, 5, ext, len);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 4 && stats.cplane_err_sect_ext11 == 1);

  // Fewer weights per bundle than configured
  set_num_bf_weights(ctx, 4);
  send_cplane_with_ext(ctx, 3, ext, len);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 5 && stats.cplane_err_sect_ext11 == 2);

  // num_bf_weights = 0: ext11 counted but not decoded
  set_num_bf_weights(ctx, 0);
  send_cplane_with_ext(ctx, 5, ext, len);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 6 && stats.cplane_err_sect_ext11 == 2);

  // 16-bit extLen past the end of the packet: an ext11 error, not counted as received
  ext[1] = 1;
  send_cplane_with_ext(ctx, 3, ext, len);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 6 && stats.cplane_err_sect_ext11 == 3 && stats.cplane_err_sect_ext1 == 0);
  assert(stats.cplane_err_sect_ext_chain == 0);

  cleanup_packet_processor(ctx);
  printf("C-Plane section extension 11 parsing passed!\n");
}

void test_cplane_section_extension_11_buffer_size(void)
{
  printf("Testing C-Plane section extension 11 buffers are sized from the carrier...\n");
  // 24-PRB carrier: at most 24 + 63 (bundleOffset) bundles
  void *ctx = init_packet_processor(1,
                                    24,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);
  handle_absolute_symbol_tick(ctx, 1000);
  set_num_bf_weights(ctx, 2);
  oru_packet_processor_stats_t stats;
  uint8_t ext[EXT11_TEST_BUF_SIZE];

  // numPrbc 0 (all 24 PRBs), bundleOffset 63, 1 PRB per bundle: 87 bundles, the maximum
  size_t len = build_ext11(ext, false, true, 1, 87, 0);
  ext[3] |= 63;
  send_cplane_with_ext(ctx, 0, ext, len);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 1 && stats.cplane_err_sect_ext11 == 0);

  // A section of 25 PRBs on this carrier would need 88 bundles: rejected, not written past the buffers
  len = build_ext11(ext, false, true, 1, 88, 0);
  ext[3] |= 63;
  send_cplane_with_ext(ctx, 25, ext, len);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 2 && stats.cplane_err_sect_ext11 == 1);

  // Changing the weight count keeps decoding (2 weights -> 4 weights, 12 bundles)
  set_num_bf_weights(ctx, 4);
  len = build_ext11(ext, false, false, 2, 12, 4);
  send_cplane_with_ext(ctx, 0, ext, len);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 3 && stats.cplane_err_sect_ext11 == 1);

  // The largest ext11 of ORU_MAX_BF_WEIGHTS weights that fits a 9600-byte MTU: 37 bundles (6 + 37 * 258 bytes, plus
  // 24 bytes of eCPRI, application and section headers = 9576), here all 24 PRBs with bundleOffset 13
  set_num_bf_weights(ctx, ORU_MAX_BF_WEIGHTS);
  len = build_ext11(ext, false, false, 1, 37, ORU_MAX_BF_WEIGHTS);
  assert(sizeof(struct xran_ecpri_hdr) + sizeof(struct xran_cp_radioapp_section1_header) + sizeof(struct xran_cp_radioapp_section1)
             + len
         <= 9600);
  ext[3] |= 13;
  send_cplane_with_ext(ctx, 0, ext, len);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 4 && stats.cplane_err_sect_ext11 == 1);

  cleanup_packet_processor(ctx);
  printf("C-Plane section extension 11 buffer sizing passed!\n");
}

void test_cplane_section_extension_other(void)
{
  printf("Testing C-Plane malformed section extensions of other types...\n");
  void *ctx = init_packet_processor(1,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);
  handle_absolute_symbol_tick(ctx, 1000);
  set_num_bf_weights(ctx, 2);
  oru_packet_processor_stats_t stats;

  // ext6 with extLen 0
  const uint8_t zero_len[] = {XRAN_CP_SECTIONEXTCMD_6, 0, 0, 0};
  send_cplane_with_ext(ctx, 0, zero_len, sizeof(zero_len));
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_sect_ext_other == 1);
  assert(stats.cplane_err_sect_ext1 == 0 && stats.cplane_err_sect_ext11 == 0 && stats.cplane_err_sect_ext_chain == 0);

  // ext6 whose 8-bit extLen runs past the packet
  const uint8_t overrun[] = {XRAN_CP_SECTIONEXTCMD_6, 2, 0, 0};
  send_cplane_with_ext(ctx, 0, overrun, sizeof(overrun));
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_sect_ext_other == 2);

  // ext19 (16-bit extLen, no constant defined) whose extLen runs past the packet
  const uint8_t overrun19[] = {19, 0, 2, 0};
  send_cplane_with_ext(ctx, 0, overrun19, sizeof(overrun19));
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_sect_ext_other == 3);

  // Malformed ext6 chained before a valid ext1: the walk stops, ext1 not reached
  const uint8_t ext1[] = {XRAN_CP_SECTIONEXTCMD_1, 2, 0x81, 0x00, 4, (uint8_t)-4, 100, (uint8_t)-100};
  uint8_t chained[4 + sizeof(ext1)] = {0x80 | XRAN_CP_SECTIONEXTCMD_6, 0, 0, 0};
  memcpy(chained + 4, ext1, sizeof(ext1));
  send_cplane_with_ext(ctx, 0, chained, sizeof(chained));
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_sect_ext_other == 4 && stats.cplane_ext1_received == 0);
  assert(stats.cplane_err_sect_ext1 == 0 && stats.cplane_err_sect_ext11 == 0 && stats.cplane_err_sect_ext_chain == 0);

  cleanup_packet_processor(ctx);
  printf("C-Plane malformed section extensions of other types passed!\n");
}

// One section of a multi-section Type 1 C-Plane message. A non-empty ext sets ef and is appended after the section.
typedef struct {
  uint16_t section_id;
  uint16_t beam_id;
  int start_prbc;
  int num_prbc;
  const uint8_t *ext;
  size_t ext_len;
  int sym_inc;
  int num_symbol; // 0 means 1
} test_section1_t;

// Sends one Type 1 C-Plane message for eAxC 0 at symbol sym (numerology mu) carrying n sections, with numOfSections set
// to num_sections, which may differ from n to build a truncated message.
static void send_cplane_sections(void *ctx, int dir, int mu, uint64_t sym, int num_sections, const test_section1_t *sec, int n)
{
  const int slots_per_subframe = 1 << mu;
  const int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  const int slot_in_frame = (sym % num_symbols_per_frame) / 14;
  struct rte_mbuf *mbuf = rte_pktmbuf_alloc(mp);
  assert(mbuf != NULL);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);
  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(mbuf, sizeof(struct xran_cp_radioapp_section1_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = dir;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
  apphdr->cmnhdr.field.frameId = (sym / num_symbols_per_frame) % 256;
  apphdr->cmnhdr.field.subframeId = slot_in_frame / slots_per_subframe;
  apphdr->cmnhdr.field.slotId = slot_in_frame % slots_per_subframe;
  apphdr->cmnhdr.field.startSymbolId = sym % 14;
  apphdr->cmnhdr.numOfSections = num_sections;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);
  for (int i = 0; i < n; i++) {
    struct xran_cp_radioapp_section1 *s =
        (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(mbuf, sizeof(struct xran_cp_radioapp_section1));
    assert(s != NULL);
    memset(s, 0, sizeof(*s));
    s->hdr.u.s1.numSymbol = sec[i].num_symbol > 0 ? sec[i].num_symbol : 1;
    s->hdr.u.s1.beamId = sec[i].beam_id;
    s->hdr.u.s1.ef = sec[i].ext_len > 0;
    s->hdr.u1.common.sectionId = sec[i].section_id;
    s->hdr.u1.common.symInc = sec[i].sym_inc;
    s->hdr.u1.common.startPrbc = sec[i].start_prbc;
    s->hdr.u1.common.numPrbc = sec[i].num_prbc;
    xran_swap_be64_inplace(s);
    if (sec[i].ext_len > 0) {
      uint8_t *dst = (uint8_t *)rte_pktmbuf_append(mbuf, sec[i].ext_len);
      assert(dst != NULL);
      memcpy(dst, sec[i].ext, sec[i].ext_len);
    }
  }
  handle_cplane_packet(ctx, mbuf);
}

// Sends an uncompressed DL U-Plane packet for eAxC 0 at target_sym, filled with pattern.
static void send_dl_uplane(void *ctx, int mu, uint64_t target_sym, int section_id, int start_prbu, int num_prbu, uint16_t pattern)
{
  const int slots_per_subframe = 1 << mu;
  const int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  const int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  struct rte_mbuf *mbuf = rte_pktmbuf_alloc(mp);
  assert(mbuf != NULL);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);
  struct radio_app_common_hdr *app = (struct radio_app_common_hdr *)rte_pktmbuf_append(mbuf, sizeof(struct radio_app_common_hdr));
  app->frame_id = (target_sym / num_symbols_per_frame) % 256;
  app->sf_slot_sym.subframe_id = slot_in_frame / slots_per_subframe;
  app->sf_slot_sym.slot_id = slot_in_frame % slots_per_subframe;
  app->sf_slot_sym.symb_id = target_sym % 14;
  app->sf_slot_sym.value = rte_cpu_to_be_16(app->sf_slot_sym.value);
  struct data_section_hdr *data = (struct data_section_hdr *)rte_pktmbuf_append(mbuf, sizeof(struct data_section_hdr));
  data->fields.num_prbu = num_prbu;
  data->fields.start_prbu = start_prbu;
  data->fields.sect_id = section_id;
  data->fields.all_bits = rte_cpu_to_be_32(data->fields.all_bits);
  uint16_t *iq = (uint16_t *)rte_pktmbuf_append(mbuf, num_prbu * 12 * 4);
  assert(iq != NULL);
  for (int j = 0; j < num_prbu * 12 * 2; j++)
    iq[j] = rte_cpu_to_be_16(pattern);
  handle_uplane_packet(ctx, mbuf);
}

// Issue 759: every section of a multi-section DL message is registered, so U-Plane for each sectionId is accepted
void test_dl_multi_section_message(void)
{
  printf("Testing DL multi-section C-Plane message...\n");
  const int mu = 1;
  void *ctx = init_packet_processor(mu,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);
  uint64_t current_sym = 1000;
  handle_absolute_symbol_tick(ctx, current_sym);
  const uint64_t target_sym = current_sym + 7;

  // Two sections on beam 10 and one on beam 11, as a DU packing several channels into one message
  const test_section1_t sections[3] = {{0, 10, 0, 10}, {1, 10, 10, 10}, {2, 11, 20, 10}};
  send_cplane_sections(ctx, XRAN_DIR_DL, mu, target_sym, 3, sections, 3);
  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.total_cplane == 1 && stats.cplane_received_dl == 1);
  assert(stats.cplane_err_hdr == 0 && stats.cplane_err_dup == 0);

  // The same message again: its sections are duplicates, counted once for the message
  send_cplane_sections(ctx, XRAN_DIR_DL, mu, target_sym, 3, sections, 3);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.total_cplane == 2 && stats.cplane_err_dup == 1 && stats.cplane_err_dup_dl == 1);

  current_sym += 3;
  handle_absolute_symbol_tick(ctx, current_sym);
  const uint16_t patterns[3] = {0x1111, 0x2222, 0x3333};
  for (int i = 0; i < 3; i++)
    send_dl_uplane(ctx, mu, target_sym, sections[i].section_id, sections[i].start_prbc, sections[i].num_prbc, patterns[i]);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.uplane_missing_cplane == 0);

  current_sym += 10;
  handle_absolute_symbol_tick(ctx, current_sym);
  const int num_symbols_per_frame = 10 * (1 << mu) * 14;
  uint32_t output_iq[273 * 12] = {0};
  uint32_t *txdataF[1] = {output_iq};
  dl_iq_stream_t dl_streams[MAX_DL_FRAGMENTS_PER_SYMBOL];
  uint32_t dl_iq_arena[DL_IQ_ARENA_PRBS(273) * 12];
  int frame, slot, symbol, n;
  uint64_t hyper_frame;
  do {
    n = read_dl_iq_streams(ctx, dl_streams, dl_iq_arena, MAX_DL_FRAGMENTS_PER_SYMBOL, &hyper_frame, &frame, &slot, &symbol);
    test_assemble_streams(txdataF, 1, 273, dl_streams, n, NULL);
  } while (!(frame == (int)(target_sym / num_symbols_per_frame) % 1024 && slot == (int)(target_sym % num_symbols_per_frame) / 14
             && symbol == (int)(target_sym % 14)));

  // Each PRB run comes back under the beam its section declared
  assert(n == 3);
  for (int i = 0; i < n; i++) {
    const int k = dl_streams[i].start_prb / 10;
    assert(dl_streams[i].num_prb == 10 && dl_streams[i].beam_id == sections[k].beam_id);
  }
  const uint16_t *out_iq = (const uint16_t *)output_iq;
  for (int re = 0; re < 30 * 12 * 2; re++)
    assert(out_iq[re] == patterns[re / (10 * 12 * 2)]);

  cleanup_packet_processor(ctx);
  printf("DL multi-section C-Plane message passed!\n");
}

static void *init_ul_test_ctx(void)
{
  void *ctx = init_packet_processor(1,
                                    100,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf_no_frag,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);
  // Pattern: 5 slots, 2 DL, 2 UL. Symbols 0-27 DL, 42-69 UL.
  handle_absolute_symbol_tick(ctx, 47);
  return ctx;
}

// Every section of a multi-section UL message gets its own job
void test_ul_multi_section_message(void)
{
  printf("Testing UL multi-section C-Plane message...\n");
  void *ctx = init_ul_test_ctx();
  const test_section1_t sections[2] = {{5, 3, 0, 20}, {6, 4, 20, 30}};
  send_cplane_sections(ctx, XRAN_DIR_UL, 1, 52, 2, sections, 2);

  for (int i = 0; i < 2; i++) {
    ul_job_t job;
    assert(poll_ul_job(ctx, &job) == 0);
    assert(job.response_payload.section_id == sections[i].section_id);
    assert(job.beam_id == sections[i].beam_id);
    assert(job.start_prb == sections[i].start_prbc && job.num_prb == sections[i].num_prbc);
  }
  ul_job_t job;
  assert(poll_ul_job(ctx, &job) != 0);
  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_received_ul == 1 && stats.cplane_err_hdr == 0);

  cleanup_packet_processor(ctx);
  printf("UL multi-section C-Plane message passed!\n");
}

static int count_ul_jobs(void *ctx)
{
  int n = 0;
  ul_job_t job;
  while (poll_ul_job(ctx, &job) == 0)
    n++;
  return n;
}

// Timing is a message field: a late or early multi-section message counts once, like a single-section one, and
// registers none of its sections
void test_multi_section_timing_counted_once(void)
{
  printf("Testing multi-section C-Plane timing counters...\n");
  void *ctx = init_ul_test_ctx();
  const test_section1_t sections[3] = {{0, 1, 0, 4}, {1, 2, 4, 4}, {2, 3, 8, 4}};
  oru_packet_processor_stats_t stats;

  // Now is symbol 47; the C-Plane window is 2 to 11 symbols ahead
  send_cplane_sections(ctx, XRAN_DIR_UL, 1, 48, 3, sections, 3);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_late == 1 && stats.cplane_err_early == 0);
  send_cplane_sections(ctx, XRAN_DIR_UL, 1, 60, 3, sections, 3);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_late == 1 && stats.cplane_err_early == 1);
  assert(count_ul_jobs(ctx) == 0);

  // In the window: every section is registered and nothing is counted
  send_cplane_sections(ctx, XRAN_DIR_UL, 1, 52, 3, sections, 3);
  assert(count_ul_jobs(ctx) == 3);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_late == 1 && stats.cplane_err_early == 1 && stats.ul_tdd_mismatch == 0);

  cleanup_packet_processor(ctx);
  printf("Multi-section C-Plane timing counters passed!\n");
}

// Sections after one carrying extensions are found past its chain. A message shorter than numOfSections, or a section
// with a malformed chain, keeps the sections before the error and drops the rest.
void test_multi_section_extensions_and_truncation(void)
{
  printf("Testing multi-section C-Plane extensions and truncation...\n");
  void *ctx = init_ul_test_ctx();
  set_num_bf_weights(ctx, 2);
  oru_packet_processor_stats_t stats;

  // ext1, BFP 8-bit, exponent 0, 2 weights: 2 words
  const uint8_t ext1[] = {XRAN_CP_SECTIONEXTCMD_1, 2, 0x81, 0x00, 4, (uint8_t)-4, 100, (uint8_t)-100};
  // ext11 for a 4-PRB section, 2 bundles of 2 PRBs
  uint8_t ext11[EXT11_TEST_BUF_SIZE];
  const size_t ext11_len = build_ext11(ext11, false, false, 2, 2, 2);
  const test_section1_t with_ext[3] = {{0, 1, 0, 4, ext1, sizeof(ext1)}, {1, 2, 4, 4, ext11, ext11_len}, {2, 3, 8, 4}};
  send_cplane_sections(ctx, XRAN_DIR_UL, 1, 52, 3, with_ext, 3);
  assert(count_ul_jobs(ctx) == 3);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext1_received == 1 && stats.cplane_ext11_received == 1);
  assert(stats.cplane_err_sect_ext1 == 0 && stats.cplane_err_sect_ext11 == 0 && stats.cplane_err_hdr == 0);

  // numOfSections promises 3 sections, the message holds 2
  const test_section1_t plain[2] = {{0, 1, 0, 4}, {1, 2, 4, 4}};
  send_cplane_sections(ctx, XRAN_DIR_UL, 1, 52, 3, plain, 2);
  assert(count_ul_jobs(ctx) == 2);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_hdr == 1);

  // extLen = 0 on section 0: section 0 is kept, section 1 can't be located
  const uint8_t zero_len[] = {XRAN_CP_SECTIONEXTCMD_1, 0, 0x81, 0x00};
  const test_section1_t malformed[2] = {{0, 1, 0, 4, zero_len, sizeof(zero_len)}, {1, 2, 4, 4}};
  send_cplane_sections(ctx, XRAN_DIR_UL, 1, 52, 2, malformed, 2);
  ul_job_t job;
  assert(poll_ul_job(ctx, &job) == 0 && job.response_payload.section_id == 0);
  assert(poll_ul_job(ctx, &job) != 0);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_sect_ext1 == 1 && stats.cplane_err_hdr == 1);

  // numOfSections = 0: nothing is registered, counted as a header error
  send_cplane_sections(ctx, XRAN_DIR_UL, 1, 52, 0, plain, 2);
  assert(count_ul_jobs(ctx) == 0);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_hdr == 2 && stats.total_cplane == 4);

  cleanup_packet_processor(ctx);
  printf("Multi-section C-Plane extensions and truncation passed!\n");
}

// O-RAN CUS 7.5.3.1: a sectionId cited twice in one message (e.g. CSI-RS and PDSCH on complementary reMasks) is a
// legal repeat, not a duplicate. The first citation is used, and UL gets one job per sectionId. sectionId 4095 means no
// sectionId coupling, so its sections aren't repeats.
void test_section_id_repeated(void)
{
  printf("Testing repeated sectionId within a C-Plane message...\n");
  const int mu = 1;
  void *ctx = init_packet_processor(mu,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);
  uint64_t current_sym = 1000;
  handle_absolute_symbol_tick(ctx, current_sym);
  const uint64_t target_sym = current_sym + 7;

  // sectionId 0 on beam 10, cited again on beam 11 over the same PRBs
  const test_section1_t dl[3] = {{0, 10, 0, 10}, {0, 11, 0, 10}, {1, 10, 10, 10}};
  send_cplane_sections(ctx, XRAN_DIR_DL, mu, target_sym, 3, dl, 3);
  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_section_repeated == 1 && stats.cplane_err_dup == 0);

  current_sym += 3;
  handle_absolute_symbol_tick(ctx, current_sym);
  send_dl_uplane(ctx, mu, target_sym, 0, 0, 10, 0x1111);
  send_dl_uplane(ctx, mu, target_sym, 1, 10, 10, 0x2222);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.uplane_missing_cplane == 0 && stats.uplane_err_dup == 0);

  current_sym += 10;
  handle_absolute_symbol_tick(ctx, current_sym);
  const int num_symbols_per_frame = 10 * (1 << mu) * 14;
  dl_iq_stream_t dl_streams[MAX_DL_FRAGMENTS_PER_SYMBOL];
  uint32_t dl_iq_arena[DL_IQ_ARENA_PRBS(273) * 12];
  int frame, slot, symbol, n;
  uint64_t hyper_frame;
  do {
    n = read_dl_iq_streams(ctx, dl_streams, dl_iq_arena, MAX_DL_FRAGMENTS_PER_SYMBOL, &hyper_frame, &frame, &slot, &symbol);
  } while (!(frame == (int)(target_sym / num_symbols_per_frame) % 1024 && slot == (int)(target_sym % num_symbols_per_frame) / 14
             && symbol == (int)(target_sym % 14)));
  // Both sections come back under the first citation's beam
  assert(n == 2);
  for (int i = 0; i < n; i++)
    assert(dl_streams[i].num_prb == 10 && dl_streams[i].beam_id == 10);
  cleanup_packet_processor(ctx);

  ctx = init_ul_test_ctx();
  const test_section1_t ul[3] = {{5, 3, 0, 20}, {5, 4, 0, 20}, {6, 3, 20, 20}};
  send_cplane_sections(ctx, XRAN_DIR_UL, 1, 52, 3, ul, 3);
  ul_job_t job;
  assert(poll_ul_job(ctx, &job) == 0 && job.response_payload.section_id == 5 && job.beam_id == 3);
  assert(poll_ul_job(ctx, &job) == 0 && job.response_payload.section_id == 6);
  assert(poll_ul_job(ctx, &job) != 0);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_section_repeated == 1);

  const test_section1_t uncoupled[2] = {{4095, 3, 0, 20}, {4095, 4, 20, 20}};
  send_cplane_sections(ctx, XRAN_DIR_UL, 1, 52, 2, uncoupled, 2);
  assert(count_ul_jobs(ctx) == 2);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_section_repeated == 1);
  cleanup_packet_processor(ctx);
  printf("Repeated sectionId within a C-Plane message passed!\n");
}

// One section of a Type 3 C-Plane message. A non-empty ext sets ef and is appended after the section.
typedef struct {
  uint16_t section_id;
  uint16_t beam_id;
  const uint8_t *ext;
  size_t ext_len;
  bool all_prbs; // numPrbc 0 (all carrier PRBs) instead of 20
  uint16_t start_prb;
} test_section3_t;

// Sends one 4-symbol PRACH (Type 3) C-Plane message for PRACH stream 0 at symbol sym carrying n sections, with
// numOfSections set to num_sections.
static void send_prach_cplane(void *ctx, uint64_t sym, int num_sections, const test_section3_t *sec, int n)
{
  const int slots_per_subframe = 2;
  const int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  const int slot_in_frame = (sym % num_symbols_per_frame) / 14;
  struct rte_mbuf *mbuf = rte_pktmbuf_alloc(mp);
  assert(mbuf != NULL);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);
  struct xran_cp_radioapp_section3_header *apphdr =
      (struct xran_cp_radioapp_section3_header *)rte_pktmbuf_append(mbuf, sizeof(struct xran_cp_radioapp_section3_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = XRAN_DIR_UL;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
  apphdr->cmnhdr.field.frameId = (sym / num_symbols_per_frame) % 256;
  apphdr->cmnhdr.field.subframeId = slot_in_frame / slots_per_subframe;
  apphdr->cmnhdr.field.slotId = slot_in_frame % slots_per_subframe;
  apphdr->cmnhdr.field.startSymbolId = sym % 14;
  apphdr->cmnhdr.field.filterIndex = XRAN_FILTERINDEX_PRACH_012;
  apphdr->cmnhdr.numOfSections = num_sections;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_3;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);
  for (int i = 0; i < n; i++) {
    struct xran_cp_radioapp_section3 *s =
        (struct xran_cp_radioapp_section3 *)rte_pktmbuf_append(mbuf, sizeof(struct xran_cp_radioapp_section3));
    assert(s != NULL);
    memset(s, 0, sizeof(*s));
    s->hdr.u.s3.numSymbol = 4;
    s->hdr.u.s3.beamId = sec[i].beam_id;
    s->hdr.u.s3.ef = sec[i].ext_len > 0;
    s->hdr.u1.common.sectionId = sec[i].section_id;
    s->hdr.u1.common.numPrbc = sec[i].all_prbs ? 0 : 20;
    s->hdr.u1.common.startPrbc = sec[i].start_prb;
    xran_swap_be64_inplace(s);
    if (sec[i].ext_len > 0) {
      uint8_t *dst = (uint8_t *)rte_pktmbuf_append(mbuf, sec[i].ext_len);
      assert(dst != NULL);
      memcpy(dst, sec[i].ext, sec[i].ext_len);
    }
  }
  handle_cplane_packet(ctx, mbuf);
}

static int g_prach_section_ids[16];

// Records the sectionId of each PRACH U-Plane packet sent
// O-RAN CUS 7.5.3.3: symInc = 1 moves the message's symbol number to the symbol after the previous section, for that
// section and the next ones. The OAI DU sends one one-symbol section per symbol this way (RunSlotPrbMapBySymbol). A
// section moved out of the DL/UL symbols is a TDD mismatch; the sections before it are kept.
void test_section_sym_inc(void)
{
  printf("Testing symInc in a multi-section C-Plane message...\n");
  const int mu = 1;
  void *ctx = init_packet_processor(mu,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);
  // Symbols 1050-1077 are DL (pattern of 70 symbols, 0-27 DL); the C-Plane window is 5 to 11 symbols ahead
  uint64_t current_sym = 1050;
  handle_absolute_symbol_tick(ctx, current_sym);
  const uint64_t target_sym = current_sym + 6;
  // One section per symbol: 1056, 1057, 1058, 1059
  const test_section1_t per_symbol[4] = {{0, 10, 0, 10},
                                         {1, 10, 0, 10, NULL, 0, 1},
                                         {2, 10, 0, 10, NULL, 0, 1},
                                         {3, 10, 0, 10, NULL, 0, 1}};
  send_cplane_sections(ctx, XRAN_DIR_DL, mu, target_sym, 4, per_symbol, 4);
  // A 2-symbol section (1056-1057), then symInc: the next section is at 1058, not 1057
  const test_section1_t multi_symbol[2] = {{10, 11, 20, 10, NULL, 0, 0, 2}, {11, 11, 20, 10, NULL, 0, 1}};
  send_cplane_sections(ctx, XRAN_DIR_DL, mu, target_sym, 2, multi_symbol, 2);
  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_early == 0 && stats.cplane_err_dup == 0 && stats.dl_tdd_mismatch == 0);

  // The U-Plane window is 2 to 8 symbols ahead: every symbol finds its section
  current_sym += 3;
  handle_absolute_symbol_tick(ctx, current_sym);
  for (int i = 0; i < 4; i++)
    send_dl_uplane(ctx, mu, target_sym + i, i, 0, 10, 0x1111);
  send_dl_uplane(ctx, mu, target_sym, 10, 20, 10, 0x2222);
  send_dl_uplane(ctx, mu, target_sym + 1, 10, 20, 10, 0x2222);
  send_dl_uplane(ctx, mu, target_sym + 2, 11, 20, 10, 0x2222);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.uplane_err_late == 0 && stats.uplane_missing_cplane == 0 && stats.uplane_err_dup == 0);
  cleanup_packet_processor(ctx);

  // UL symbols are 42-69 and now is 47: sections at 52, 53, 54, 55 are symbols 10-13 of slot 3
  ctx = init_ul_test_ctx();
  const test_section1_t ul[4] = {{0, 3, 0, 10}, {1, 3, 0, 10, NULL, 0, 1}, {2, 3, 0, 10, NULL, 0, 1}, {3, 3, 0, 10, NULL, 0, 1}};
  send_cplane_sections(ctx, XRAN_DIR_UL, mu, 52, 4, ul, 4);
  ul_job_t job;
  for (int i = 0; i < 4; i++) {
    assert(poll_ul_job(ctx, &job) == 0);
    assert(job.response_payload.section_id == i && job.slot_in_frame == 3 && job.symbol == 10 + i && job.num_symbols == 1);
  }
  assert(poll_ul_job(ctx, &job) != 0);
  // From 58, the 13th section is at 70, a DL symbol: it alone is dropped
  test_section1_t past_ul[13];
  for (int i = 0; i < 13; i++)
    past_ul[i] = (test_section1_t){i, 3, 0, 10, NULL, 0, i > 0};
  send_cplane_sections(ctx, XRAN_DIR_UL, mu, 58, 13, past_ul, 13);
  assert(count_ul_jobs(ctx) == 12);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.ul_tdd_mismatch == 1);
  cleanup_packet_processor(ctx);
  printf("symInc in a multi-section C-Plane message passed!\n");
}

static int test_send_mbuf_prach_section_id(void *io_controller, struct rte_mbuf **mbufs, uint32_t num_mbufs)
{
  for (uint32_t i = 0; i < num_mbufs; i++) {
    const struct xran_ecpri_hdr *ecpri = rte_pktmbuf_mtod(mbufs[i], const struct xran_ecpri_hdr *);
    const struct radio_app_common_hdr *app = (const struct radio_app_common_hdr *)(ecpri + 1);
    struct data_section_hdr sec = *(const struct data_section_hdr *)(app + 1);
    sec.fields.all_bits = rte_be_to_cpu_32(sec.fields.all_bits);
    assert(g_packets_sent < (int)(sizeof(g_prach_section_ids) / sizeof(g_prach_section_ids[0])));
    g_prach_section_ids[g_packets_sent++] = sec.fields.sect_id;
    rte_pktmbuf_free(mbufs[i]);
  }
  return num_mbufs;
}

static void *init_prach_test_ctx(void)
{
  void *ctx = init_packet_processor(1,
                                    100,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf_prach_section_id,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    TEST_PRACH_KBAR);
  assert(ctx != NULL);
  // Pattern: 5 slots, 2 DL, 2 UL. Symbols 0-27 DL, 42-69 UL.
  handle_absolute_symbol_tick(ctx, 1030);
  g_packets_sent = 0;
  return ctx;
}

// PRACH sections of one stream starting at different symbols of a slot are TDM occasions, each served at its own
// symbols under its own beam. nr-oru extracts one FDM occasion, so a second section at the same start symbol is dropped
// and counted. Sections of an earlier frame that were never served are counted when the slot is reused.
void test_prach_occasions(void)
{
  printf("Testing PRACH occasions...\n");
  void *ctx = init_prach_test_ctx();
  const uint64_t slot_sym = 1036; // symbol 0 of a slot
  const int num_symbols_per_frame = 10 * 2 * 14;
  const int frame = (slot_sym / num_symbols_per_frame) % 256;
  const int slot_in_frame = (slot_sym % num_symbols_per_frame) / 14;
  oru_packet_processor_stats_t stats;

  // Three 4-symbol TDM occasions: symbols 0-3, 4-7 and 8-11
  const test_section3_t occasions[3] = {{1, 5}, {2, 6}, {3, 7}};
  for (int i = 0; i < 3; i++)
    send_prach_cplane(ctx, slot_sym + 4 * i, 1, &occasions[i], 1);
  for (int s = 0; s < 12; s++)
    assert(get_prach_beam_id(ctx, slot_in_frame, 0, s) == occasions[s / 4].beam_id);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, 12) == -1);

  // A second section at symbol 0 is a second FDM occasion: dropped, the first one is kept
  const test_section3_t fdm = {4, 8};
  send_prach_cplane(ctx, slot_sym, 1, &fdm, 1);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, 0) == 5);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.prach_fdm_unsupported == 1 && stats.cplane_err_dup_prach == 0);

  // Same sectionId again: a duplicate
  send_prach_cplane(ctx, slot_sym, 1, &occasions[0], 1);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_dup_prach == 1 && stats.prach_fdm_unsupported == 1);

  // Each symbol is served from the occasion covering it
  uint32_t iq_input[100 * 12] = {0};
  uint32_t *txdataF[1] = {iq_input};
  for (int s = 0; s < 8; s++)
    write_prach_iq(ctx, txdataF, 1, frame, slot_in_frame, s);
  assert(g_packets_sent == 8);
  for (int i = 0; i < 8; i++)
    assert(g_prach_section_ids[i] == occasions[i / 4].section_id);

  // A fourth start symbol fills the pool, a fifth doesn't fit
  const test_section3_t extra[2] = {{5, 9}, {6, 10}};
  send_prach_cplane(ctx, slot_sym + 12, 1, &extra[0], 1);
  send_prach_cplane(ctx, slot_sym + 13, 1, &extra[1], 1);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, 12) == 9);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.prach_jobs_pool_exhausted == 1);

  // The same slot of the next frame releases the earlier jobs when the reader takes it: sectionIds 3 and 5 were never
  // served
  const test_section3_t next = {9, 11};
  handle_absolute_symbol_tick(ctx, slot_sym + num_symbols_per_frame - 6); // beam lookups resolve the symbol nearest to now
  send_prach_cplane(ctx, slot_sym + num_symbols_per_frame, 1, &next, 1);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, 0) == 11);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, 4) == -1);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.prach_sections_unserved == 2);

  cleanup_packet_processor(ctx);
  printf("PRACH occasions passed!\n");
}

// The sections of a multi-section PRACH message are found past each section's extension chain. They all start at the
// message's startSymbolId, so only the first is kept and the rest count as unsupported FDM occasions. Repeats,
// truncated messages and malformed chains are handled as for Type 1.
void test_prach_multi_section_message(void)
{
  printf("Testing PRACH multi-section C-Plane message...\n");
  void *ctx = init_prach_test_ctx();
  const int num_symbols_per_frame = 10 * 2 * 14;
  const int slot_in_frame = (1035 % num_symbols_per_frame) / 14;
  const int symbol = 1035 % 14;
  // Each case uses the same slot of a later frame, which releases the previous case's jobs
  uint64_t target_sym = 1035;
  oru_packet_processor_stats_t stats;

  // Two sections, the first with an ext1 and an unsupported extension chained after it
  const uint8_t ext[] =
      {0x80 | XRAN_CP_SECTIONEXTCMD_1, 2, 0x81, 0x00, 4, (uint8_t)-4, 100, (uint8_t)-100, XRAN_CP_SECTIONEXTCMD_6, 1, 0, 0};
  const test_section3_t two[2] = {{1, 5, ext, sizeof(ext)}, {2, 6}};
  send_prach_cplane(ctx, target_sym, 2, two, 2);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, symbol) == 5);
  uint32_t iq_input[100 * 12] = {0};
  uint32_t *txdataF[1] = {iq_input};
  const int frame = (target_sym / num_symbols_per_frame) % 256;
  write_prach_iq(ctx, txdataF, 1, frame, slot_in_frame, symbol);
  assert(g_packets_sent == 1 && g_prach_section_ids[0] == 1);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.prach_fdm_unsupported == 1);
  assert(stats.cplane_err_hdr == 0 && stats.cplane_err_sect_ext1 == 0 && stats.cplane_err_sect_ext_other == 0);

  // A sectionId cited twice: a repeat, not an FDM occasion or a duplicate
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  const test_section3_t repeated[2] = {{3, 7}, {3, 8}};
  send_prach_cplane(ctx, target_sym, 2, repeated, 2);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, symbol) == 7);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_section_repeated == 1 && stats.cplane_err_dup_prach == 0 && stats.prach_fdm_unsupported == 1);
  assert(stats.prach_sections_unserved == 0);

  // numOfSections promises 3 sections, the message holds 2
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  send_prach_cplane(ctx, target_sym, 3, two, 2);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, symbol) == 5);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_hdr == 1 && stats.prach_fdm_unsupported == 2);

  // extLen = 0 on section 0: section 0 is kept, section 1 can't be located
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  const uint8_t zero_len[] = {XRAN_CP_SECTIONEXTCMD_1, 0, 0x81, 0x00};
  const test_section3_t malformed[2] = {{4, 9, zero_len, sizeof(zero_len)}, {5, 10}};
  send_prach_cplane(ctx, target_sym, 2, malformed, 2);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, symbol) == 9);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_sect_ext1 == 1 && stats.prach_fdm_unsupported == 2);

  // numOfSections = 0: nothing is registered, counted as a header error
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  send_prach_cplane(ctx, target_sym, 0, two, 2);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_hdr == 2 && stats.cplane_received_prach == 5);

  // Section errors count once per message: two extra FDM sections count one FDM drop, and the same message resent
  // counts one duplicate
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  const test_section3_t three[3] = {{10, 1}, {11, 2}, {12, 3}};
  oru_packet_processor_stats_t before;
  get_packet_processor_stats(ctx, &before);
  send_prach_cplane(ctx, target_sym, 3, three, 3);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.prach_fdm_unsupported == before.prach_fdm_unsupported + 1);
  send_prach_cplane(ctx, target_sym, 3, three, 3);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_dup_prach == before.cplane_err_dup_prach + 1 && stats.cplane_err_dup == before.cplane_err_dup + 1);
  assert(stats.prach_fdm_unsupported == before.prach_fdm_unsupported + 2);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, symbol) == 1);

  cleanup_packet_processor(ctx);
  printf("PRACH multi-section C-Plane message passed!\n");
}

// ext1 and ext11 on the sections of a Section Type 3 (PRACH) message are decoded, with the same walk Type 1 uses and
// ext11 bundles counted in the section's PRBs. A malformed extension is counted and the section is still registered with
// its beamId.
void test_prach_section_extensions(void)
{
  printf("Testing PRACH C-Plane section extensions 1 and 11...\n");
  void *ctx = init_prach_test_ctx();
  set_num_bf_weights(ctx, 2);
  const int num_symbols_per_frame = 10 * 2 * 14;
  const int slot_in_frame = (1035 % num_symbols_per_frame) / 14;
  const int symbol = 1035 % 14;
  // Each case uses the same slot of a later frame, which releases the previous case's job
  uint64_t target_sym = 1035;
  oru_packet_processor_stats_t stats;

  // ext1, BFP 8-bit, exponent 0, 2 weights
  const uint8_t ext1[] = {XRAN_CP_SECTIONEXTCMD_1, 2, 0x81, 0x00, 4, (uint8_t)-4, 100, (uint8_t)-100};
  const test_section3_t with_ext1 = {1, 5, ext1, sizeof(ext1)};
  send_prach_cplane(ctx, target_sym, 1, &with_ext1, 1);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, symbol) == 5);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext1_received == 1 && stats.cplane_err_sect_ext1 == 0);

  // ext1 carrying fewer weights than configured: an ext1 error, the section is kept
  set_num_bf_weights(ctx, 4);
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  send_prach_cplane(ctx, target_sym, 1, &with_ext1, 1);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, symbol) == 5);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext1_received == 2 && stats.cplane_err_sect_ext1 == 1);
  set_num_bf_weights(ctx, 2);

  // ext11 with weights: 20 PRBs, 2 per bundle, 10 bundles
  uint8_t ext[EXT11_TEST_BUF_SIZE];
  size_t len = build_ext11(ext, false, false, 2, 10, 2);
  test_section3_t with_ext11 = {2, 6, ext, len};
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  send_prach_cplane(ctx, target_sym, 1, &with_ext11, 1);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, symbol) == 6);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 1 && stats.cplane_err_sect_ext11 == 0);

  // disableBFWs = 1: beamIds only, 4 PRBs per bundle, 5 bundles
  with_ext11.ext_len = build_ext11(ext, false, true, 4, 5, 0);
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  send_prach_cplane(ctx, target_sym, 1, &with_ext11, 1);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 2 && stats.cplane_err_sect_ext11 == 0);

  // bundleOffset 1 adds a bundle: 11 bundles decode, 10 don't
  with_ext11.ext_len = build_ext11(ext, false, false, 2, 11, 2);
  ext[3] |= 1;
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  send_prach_cplane(ctx, target_sym, 1, &with_ext11, 1);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 3 && stats.cplane_err_sect_ext11 == 0);
  with_ext11.ext_len = build_ext11(ext, false, false, 2, 10, 2);
  ext[3] |= 1;
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  send_prach_cplane(ctx, target_sym, 1, &with_ext11, 1);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, symbol) == 6);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 4 && stats.cplane_err_sect_ext11 == 1);

  // numPrbc 0 is all 100 carrier PRBs: 10 bundles of 10 PRBs
  with_ext11.ext_len = build_ext11(ext, false, true, 10, 10, 0);
  with_ext11.all_prbs = true;
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  send_prach_cplane(ctx, target_sym, 1, &with_ext11, 1);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 5 && stats.cplane_err_sect_ext11 == 1);
  with_ext11.all_prbs = false;

  // 16-bit extLen past the end of the packet: an ext11 error, not counted as received, the section is kept
  with_ext11.ext_len = build_ext11(ext, false, false, 2, 10, 2);
  ext[1] = 1;
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  send_prach_cplane(ctx, target_sym, 1, &with_ext11, 1);
  assert(get_prach_beam_id(ctx, slot_in_frame, 0, symbol) == 6);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_ext11_received == 5 && stats.cplane_err_sect_ext11 == 2);
  assert(stats.cplane_err_sect_ext1 == 1 && stats.cplane_err_sect_ext_chain == 0 && stats.cplane_err_hdr == 0);

  cleanup_packet_processor(ctx);
  printf("PRACH C-Plane section extensions 1 and 11 passed!\n");
}

void test_cplane_builders()
{
  printf("Testing C-Plane builders round-trip...\n");
  int mu = 1;
  void *ctx = init_packet_processor(mu, 273, 200, 400, 100, 300, 5, 5, 0, 0, 5,
                                    test_alloc_mbuf, test_send_mbuf, NULL, 1500, ru_ports(0), FH_COMP_NONE, 0);
  assert(ctx != NULL);

  uint64_t current_sym = 1000;
  handle_absolute_symbol_tick(ctx, current_sym);
  uint64_t target_sym = current_sym + 7;
  
  int num_symbols_per_frame = 10 * 2 * 14;
  uint8_t frame = (target_sym / num_symbols_per_frame) % 256;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  uint8_t subframe = slot_in_frame / 2;
  uint8_t slot = slot_in_frame % 2;
  uint8_t start_symbol = target_sym % 14;

  struct xran_radioapp_udComp_header udComp = {0};

  // DL Section 1
  struct rte_mbuf *mbuf_dl = rte_pktmbuf_alloc(mp);
  fill_cplane_section1(mbuf_dl, &g_eaxcid_config, XRAN_DIR_DL,
                       frame, subframe, slot, start_symbol,
                       0, udComp, 0, 1, 10,
                       123, 45, 1,
                       10, 20, 0xFFF, 0, 0);
  
  handle_cplane_packet(ctx, mbuf_dl);

  bool dl_cplane_received = false;
  int dl_section_id = 0;
  int dl_expected_iq = 0;
  test_get_dl_cplane_info(ctx, target_sym, 1, &dl_cplane_received, &dl_section_id, &dl_expected_iq);
  assert(dl_section_id == 123);
  assert(dl_expected_iq == 20);

  // UL Section 1
  struct rte_mbuf *mbuf_ul = rte_pktmbuf_alloc(mp);
  fill_cplane_section1(mbuf_ul, &g_eaxcid_config, XRAN_DIR_UL,
                       frame, subframe, slot, start_symbol,
                       0, udComp, 0, 2, 11,
                       321, 54, 1,
                       30, 40, 0xFFF, 0, 0);
  
  handle_cplane_packet(ctx, mbuf_ul);

  ul_job_t ul_job = {0};
  int ret = poll_ul_job(ctx, &ul_job);
  assert(ret == 0);
  assert(ul_job.response_payload.section_id == 321);
  assert(ul_job.num_prb == 40);
  assert(ul_job.start_prb == 30);
  assert(ul_job.antenna_id == 2);

  // PRACH Section 3
  struct rte_mbuf *mbuf_prach = rte_pktmbuf_alloc(mp);
  uint16_t time_offset = 15;
  uint8_t uscs = 1;
  uint8_t fftsize = 8;
  uint16_t cp_length = 100;
  uint32_t freq_offset = 999;
  
  fill_cplane_section3(mbuf_prach, &g_eaxcid_config,
                       frame, subframe, slot, start_symbol,
                       1, time_offset, uscs, fftsize,
                       cp_length, udComp, 0, 3, 12,
                       777, 88, 1,
                       50, 60, freq_offset);
  
  handle_cplane_packet(ctx, mbuf_prach);

  bool prach_active = false;
  int prach_section_id = 0;
  int prach_num_prb = 0;
  test_get_prach_cplane_info(ctx, slot_in_frame, 3, &prach_active, &prach_section_id, &prach_num_prb);
  assert(prach_active == true);
  assert(prach_section_id == 777);
  assert(prach_num_prb == 60);

  cleanup_packet_processor(ctx);
  printf("C-Plane builders round-trip passed!\n");
}

// Sends a section-1 C-plane packet for target_sym (numerology 1) with the given raw extension bytes after the section
static void send_section1(void *ctx,
                          int dir,
                          uint64_t target_sym,
                          uint16_t section_id,
                          uint16_t beam_id,
                          int start_prb,
                          int num_prbc,
                          const uint8_t *ext,
                          size_t ext_len)
{
  const int slots_per_subframe = 2;
  const int num_symbols_per_frame = 10 * slots_per_subframe * 14;
  int slot_in_frame = (target_sym % num_symbols_per_frame) / 14;
  struct rte_mbuf *mbuf = rte_pktmbuf_alloc(mp);
  assert(mbuf != NULL);
  struct xran_ecpri_hdr *ecpri = (struct xran_ecpri_hdr *)rte_pktmbuf_append(mbuf, sizeof(struct xran_ecpri_hdr));
  ecpri->ecpri_xtc_id = xran_compose_cid(&g_eaxcid_config, 0, 0, 0, 0);
  struct xran_cp_radioapp_section1_header *apphdr =
      (struct xran_cp_radioapp_section1_header *)rte_pktmbuf_append(mbuf, sizeof(struct xran_cp_radioapp_section1_header));
  memset(apphdr, 0, sizeof(*apphdr));
  apphdr->cmnhdr.field.dataDirection = dir;
  apphdr->cmnhdr.field.payloadVer = XRAN_PAYLOAD_VER;
  apphdr->cmnhdr.field.frameId = (target_sym / num_symbols_per_frame) % 256;
  apphdr->cmnhdr.field.subframeId = slot_in_frame / slots_per_subframe;
  apphdr->cmnhdr.field.slotId = slot_in_frame % slots_per_subframe;
  apphdr->cmnhdr.field.startSymbolId = target_sym % 14;
  apphdr->cmnhdr.numOfSections = 1;
  apphdr->cmnhdr.sectionType = XRAN_CP_SECTIONTYPE_1;
  apphdr->cmnhdr.field.all_bits = rte_cpu_to_be_32(apphdr->cmnhdr.field.all_bits);
  struct xran_cp_radioapp_section1 *sec =
      (struct xran_cp_radioapp_section1 *)rte_pktmbuf_append(mbuf, sizeof(struct xran_cp_radioapp_section1));
  memset(sec, 0, sizeof(*sec));
  sec->hdr.u1.common.sectionId = section_id;
  sec->hdr.u1.common.startPrbc = start_prb;
  sec->hdr.u1.common.numPrbc = num_prbc;
  sec->hdr.u.s1.numSymbol = 1;
  sec->hdr.u.s1.beamId = beam_id;
  sec->hdr.u.s1.ef = ext_len > 0;
  *((uint64_t *)sec) = rte_be_to_cpu_64(*((uint64_t *)sec));
  if (ext_len > 0) {
    uint8_t *dst = (uint8_t *)rte_pktmbuf_append(mbuf, ext_len);
    assert(dst != NULL);
    memcpy(dst, ext, ext_len);
  }
  handle_cplane_packet(ctx, mbuf);
}

// Sends a DL U-plane packet of zero IQ for target_sym (numerology 1)
// Uncompressed 16-bit ext1 carrying the 2 weights w
static size_t build_ext1_2w(uint8_t *buf, const c16_t w[2])
{
  memset(buf, 0, 12);
  buf[0] = XRAN_CP_SECTIONEXTCMD_1;
  buf[1] = 3; // 3 hdr + 8 IQ bytes, padded to 3 words
  buf[2] = 0; // bfwIqWidth 16, bfwCompMeth NONE
  const int16_t v[4] = {w[0].r, w[0].i, w[1].r, w[1].i};
  for (int i = 0; i < 4; i++) {
    buf[3 + 2 * i] = (uint16_t)v[i] >> 8;
    buf[4 + 2 * i] = v[i] & 0xFF;
  }
  return 12;
}

// Weight w of bundle b as build_ext11() writes it
static c16_t ext11_weight(int b, int w)
{
  return (c16_t){.r = (int16_t)b, .i = (int16_t)(0xFF00 | (uint8_t)-w)};
}

// Rewrites the beamIds of an ext11 from build_ext11() (weights present) to first_beam + b
static void set_ext11_beams(uint8_t *buf, int n_bundles, int n_weights, int first_beam)
{
  for (int b = 0; b < n_bundles; b++) {
    uint8_t *beam = buf + 6 + b * (2 + 4 * n_weights);
    beam[0] = (first_beam + b) >> 8;
    beam[1] = (first_beam + b) & 0xFF;
  }
}

static bool weights_equal(const c16_t *a, const c16_t *b, int n)
{
  return memcmp(a, b, n * sizeof(*a)) == 0;
}

// Sends a UL section for a symbol 7 ahead of cur_sym (in the UL part of the test TDD pattern) and returns its job
static ul_job_t send_ul_section(void *ctx, uint64_t cur_sym, uint16_t beam_id, int num_prbc, const uint8_t *ext, size_t ext_len)
{
  send_section1(ctx, XRAN_DIR_UL, cur_sym + 7, 0, beam_id, 0, num_prbc, ext, ext_len);
  ul_job_t job;
  assert(poll_ul_job(ctx, &job) == 0);
  assert(job.beam_id == beam_id);
  return job;
}

// DL: each section's weights reach the dl_iq_stream_t of its PRB runs, by section, also when two sections share a
// (eaxc, beam) stream
void test_dl_dynamic_bf_weights(void)
{
  printf("Testing DL dynamic beamforming weights...\n");
  void *ctx = init_packet_processor(1,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);
  set_num_bf_weights(ctx, 2);
  uint64_t cur_sym = 1000;
  handle_absolute_symbol_tick(ctx, cur_sym);
  uint64_t target_sym = cur_sym + 7;

  // Section 1: beam 5 with ext1 weights, PRBs 0-1. Section 2: ext11, PRBs 10-12 in 2-PRB bundles (beams 100, 101).
  // Section 3: beam 5 again without an extension, PRBs 20-21, sharing section 1's stream. Section 4: beam 6, never
  // given weights.
  const c16_t w1[2] = {{1000, -1000}, {-2000, 2000}};
  uint8_t ext1[12];
  size_t ext1_len = build_ext1_2w(ext1, w1);
  static uint8_t ext11[EXT11_TEST_BUF_SIZE];
  size_t ext11_len = build_ext11(ext11, false, false, 2, 2, 2);
  send_section1(ctx, XRAN_DIR_DL, target_sym, 1, 5, 0, 2, ext1, ext1_len);
  send_section1(ctx, XRAN_DIR_DL, target_sym, 2, 9, 10, 3, ext11, ext11_len);
  send_section1(ctx, XRAN_DIR_DL, target_sym, 3, 5, 20, 2, NULL, 0);
  send_section1(ctx, XRAN_DIR_DL, target_sym, 4, 6, 30, 1, NULL, 0);
  oru_packet_processor_stats_t stats;
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_late == 0 && stats.cplane_err_early == 0 && stats.dl_tdd_mismatch == 0);
  assert(stats.bfw_updates == 3);

  cur_sym += 3;
  handle_absolute_symbol_tick(ctx, cur_sym);
  send_dl_uplane(ctx, 1, target_sym, 1, 0, 2, 0);
  // Section 2 split into two U-plane fragments: both carry the section's bundles
  send_dl_uplane(ctx, 1, target_sym, 2, 10, 1, 0);
  send_dl_uplane(ctx, 1, target_sym, 2, 11, 2, 0);
  send_dl_uplane(ctx, 1, target_sym, 3, 20, 2, 0);
  send_dl_uplane(ctx, 1, target_sym, 4, 30, 1, 0);
  cur_sym += 10;
  handle_absolute_symbol_tick(ctx, cur_sym);

  dl_iq_stream_t streams[MAX_DL_FRAGMENTS_PER_SYMBOL];
  static uint32_t dl_iq_arena[DL_IQ_ARENA_PRBS(273) * 12];
  int n;
  uint64_t hyper_frame;
  int frame, slot, symbol;
  do {
    n = read_dl_iq_streams(ctx, streams, dl_iq_arena, MAX_DL_FRAGMENTS_PER_SYMBOL, &hyper_frame, &frame, &slot, &symbol);
  } while (
      !(frame == (int)((target_sym / 280) % 1024) && slot == (int)((target_sym % 280) / 14) && symbol == (int)(target_sym % 14)));
  assert(n == 5);

  int checked = 0;
  for (int i = 0; i < n; i++) {
    const dl_iq_stream_t *st = &streams[i];
    uint16_t beam_id;
    c16_t w[2];
    if (st->start_prb == 0 || st->start_prb == 20) {
      // ext1, and the later section of the same beam reusing those weights
      assert(st->beam_id == 5);
      // Each section of the shared stream has its own set
      assert(st->bfw.num_bundles == 1 && st->bfw.first_prb == st->start_prb && st->bfw.bundle_prbs == 2);
      assert(oru_bfw_bundle(&st->bfw, st->start_prb + 1) == 0);
      assert(get_bf_weights(ctx, &st->bfw, 0, &beam_id, w) == 2);
      assert(beam_id == 5 && weights_equal(w, w1, 2));
    } else if (st->start_prb == 10 || st->start_prb == 11) {
      assert(st->bfw.num_bundles == 2 && st->bfw.bundle_prbs == 2 && st->bfw.first_prb == 10);
      assert(oru_bfw_bundle(&st->bfw, 11) == 0 && oru_bfw_bundle(&st->bfw, 12) == 1);
      for (int b = 0; b < 2; b++) {
        assert(get_bf_weights(ctx, &st->bfw, b, &beam_id, w) == 2);
        assert(beam_id == 100 + b);
        assert(weights_equal(w, (c16_t[]){ext11_weight(b, 0), ext11_weight(b, 1)}, 2));
      }
    } else {
      // No weights were ever set for beam 6: static codebook
      assert(st->start_prb == 30 && st->beam_id == 6 && st->bfw.num_bundles == 0);
    }
    checked++;
  }
  assert(checked == 5);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.bfw_stale == 0);

  cleanup_packet_processor(ctx);
  printf("DL dynamic beamforming weights passed!\n");
}

// The beamId -> weights cache: hits, misses, snapshots that outlive an update, beamId 0, pool exhaustion, ring wrap
// and a weight count change
void test_bf_weight_cache(void)
{
  printf("Testing beamforming weight cache...\n");
  void *ctx = init_packet_processor(1,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);
  // 1030 + 7 is in the UL slots of the 5-slot pattern
  const uint64_t cur_sym = 1030;
  handle_absolute_symbol_tick(ctx, cur_sym);
  oru_packet_processor_stats_t stats;
  uint16_t beam_id;
  c16_t w[2];
  const c16_t w1[2] = {{1, 2}, {3, 4}};
  const c16_t w2[2] = {{5, 6}, {7, 8}};
  uint8_t ext1[12];
  size_t ext1_len = build_ext1_2w(ext1, w1);

  // num_bf_weights 0: no dynamic weights at all, even with ext1
  ul_job_t job = send_ul_section(ctx, cur_sym, 7, 4, ext1, ext1_len);
  assert(job.bfw.num_bundles == 0);

  set_num_bf_weights(ctx, 2);
  // Never-set beamId: static codebook
  job = send_ul_section(ctx, cur_sym, 7, 4, NULL, 0);
  assert(job.bfw.num_bundles == 0);

  // ext1 sets beam 7; a later section citing beam 7 without an extension gets the same weights
  ul_job_t job_w1 = send_ul_section(ctx, cur_sym, 7, 4, ext1, ext1_len);
  assert(job_w1.bfw.num_bundles == 1 && job_w1.bfw.bundle_prbs == 4 && job_w1.bfw.first_prb == 0);
  assert(get_bf_weights(ctx, &job_w1.bfw, 0, &beam_id, w) == 2 && beam_id == 7 && weights_equal(w, w1, 2));
  ul_job_t job_hit = send_ul_section(ctx, cur_sym, 7, 4, NULL, 0);
  assert(get_bf_weights(ctx, &job_hit.bfw, 0, &beam_id, w) == 2 && weights_equal(w, w1, 2));
  // The same weights again are not an update
  send_ul_section(ctx, cur_sym, 7, 4, ext1, ext1_len);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.bfw_updates == 1);

  // New weights for beam 7: new sections get them, the earlier section keeps the ones it was sent with
  build_ext1_2w(ext1, w2);
  ul_job_t job_w2 = send_ul_section(ctx, cur_sym, 7, 4, ext1, ext1_len);
  assert(get_bf_weights(ctx, &job_w2.bfw, 0, &beam_id, w) == 2 && weights_equal(w, w2, 2));
  assert(get_bf_weights(ctx, &job_hit.bfw, 0, &beam_id, w) == 2 && weights_equal(w, w1, 2));
  job = send_ul_section(ctx, cur_sym, 7, 4, NULL, 0);
  assert(get_bf_weights(ctx, &job.bfw, 0, &beam_id, w) == 2 && weights_equal(w, w2, 2));

  // beamId 0 is no beamforming: its ext1 weights are not stored
  job = send_ul_section(ctx, cur_sym, 0, 4, ext1, ext1_len);
  assert(job.bfw.num_bundles == 0);

  // ext11 without weights uses the stored weights of each bundle's beamId: beam 100 has none, beam 7 has w2
  static uint8_t ext11[EXT11_TEST_BUF_SIZE];
  size_t len = build_ext11(ext11, false, true, 2, 2, 0);
  ext11[8] = 7; // second bundle's beamId (5-byte header, then 2 bytes per bundle)
  job = send_ul_section(ctx, cur_sym, 3, 4, ext11, len);
  assert(job.bfw.num_bundles == 2);
  assert(get_bf_weights(ctx, &job.bfw, 0, &beam_id, w) == 0 && beam_id == 100);
  assert(get_bf_weights(ctx, &job.bfw, 1, &beam_id, w) == 2 && beam_id == 7 && weights_equal(w, w2, 2));
  get_packet_processor_stats(ctx, &stats);
  assert(stats.bfw_updates == 2 && stats.bfw_stale == 0);

  // A new beamId for every bundle of every layer in each slot: 16 ext11 x 273 bundles of new beams are all stored
  len = build_ext11(ext11, false, false, 1, 273, 2);
  for (int p = 0; p < 16; p++) {
    set_ext11_beams(ext11, 273, 2, 1000 + 273 * p);
    send_ul_section(ctx, cur_sym, 3, 0, ext11, len);
  }
  get_packet_processor_stats(ctx, &stats);
  assert(stats.bfw_updates == 2 + 273 * 16);
  // New weights for beam 7: the section that read the old ones keeps them, as their slot goes to the back of the free
  // list
  build_ext1_2w(ext1, w1);
  job = send_ul_section(ctx, cur_sym, 7, 4, ext1, ext1_len);
  assert(get_bf_weights(ctx, &job.bfw, 0, &beam_id, w) == 2 && weights_equal(w, w1, 2));
  assert(get_bf_weights(ctx, &job_w2.bfw, 0, &beam_id, w) == 2 && weights_equal(w, w2, 2));
  // ...until the free slots ahead of it are used, at least 32768. New weights in each pass over dynamic beamIds
  // 16528..32767, one pass per slot.
  int stores = 0;
  for (int pass = 1; get_bf_weights(ctx, &job_w2.bfw, 0, &beam_id, w) == 2; pass++) {
    for (int b = 0; b < 273; b++)
      ext11[6 + b * 10 + 3] = pass; // first weight of bundle b
    for (int first = 16528; first + 273 <= 32768; first += 273, stores += 273) {
      set_ext11_beams(ext11, 273, 2, first);
      send_ul_section(ctx, cur_sym, 3, 0, ext11, len);
    }
  }
  assert(stores >= 32768);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.bfw_stale == 1);

  // Ring wrap: after 2^18 more bundle refs, an old section's refs are overwritten
  ul_job_t job_old = send_ul_section(ctx, cur_sym, 7, 4, NULL, 0);
  len = build_ext11(ext11, false, true, 1, 273, 0);
  for (int p = 0; p < (1 << 18) / 273 + 1; p++)
    send_ul_section(ctx, cur_sym, 3, 0, ext11, len);
  assert(get_bf_weights(ctx, &job_old.bfw, 0, &beam_id, w) == -1);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.bfw_stale == 2);

  // Changing the weight count drops all stored weights
  job = send_ul_section(ctx, cur_sym, 7, 4, NULL, 0);
  set_num_bf_weights(ctx, 4);
  assert(get_bf_weights(ctx, &job.bfw, 0, &beam_id, w) == -1);
  job = send_ul_section(ctx, cur_sym, 7, 4, NULL, 0);
  assert(job.bfw.num_bundles == 0);

  cleanup_packet_processor(ctx);
  printf("Beamforming weight cache passed!\n");
}

// Vectors of more than one weight count in one O-RU
void test_bf_weight_counts(void)
{
  printf("Testing beamforming weight counts...\n");
  void *ctx = init_packet_processor(1,
                                    273,
                                    200,
                                    400,
                                    100,
                                    300,
                                    2,
                                    2,
                                    0,
                                    0,
                                    5,
                                    test_alloc_mbuf,
                                    test_send_mbuf,
                                    NULL,
                                    1500,
                                    ru_ports(0),
                                    FH_COMP_NONE,
                                    0);
  assert(ctx != NULL);
  // 1030 + 7 is in the UL slots of the 5-slot pattern
  const uint64_t cur_sym = 1030;
  handle_absolute_symbol_tick(ctx, cur_sym);
  const int counts[2] = {2, 6};
  set_bf_weight_counts(ctx, counts, 2);
  oru_packet_processor_stats_t stats;
  uint16_t beam_id;
  c16_t w[ORU_MAX_BF_WEIGHTS];

  // ext1 with 2 weights for beam 7
  const c16_t w1[2] = {{1, 2}, {3, 4}};
  uint8_t ext1[12];
  size_t ext1_len = build_ext1_2w(ext1, w1);
  ul_job_t job = send_ul_section(ctx, cur_sym, 7, 4, ext1, ext1_len);
  assert(get_bf_weights(ctx, &job.bfw, 0, &beam_id, w) == 2 && beam_id == 7 && weights_equal(w, w1, 2));

  // ext11 with 6 weights for beams 100 and 101
  static uint8_t ext11[EXT11_TEST_BUF_SIZE];
  size_t len = build_ext11(ext11, false, false, 2, 2, 6);
  job = send_ul_section(ctx, cur_sym, 3, 4, ext11, len);
  assert(job.bfw.num_bundles == 2);
  for (int b = 0; b < 2; b++) {
    assert(get_bf_weights(ctx, &job.bfw, b, &beam_id, w) == 6 && beam_id == 100 + b);
    for (int k = 0; k < 6; k++)
      assert(w[k].r == ext11_weight(b, k).r && w[k].i == ext11_weight(b, k).i);
  }

  // ext11 without weights: each bundle gets the weights of its beamId, whatever their count
  len = build_ext11(ext11, false, true, 2, 2, 0);
  ext11[8] = 7; // second bundle's beamId (5-byte header, then 2 bytes per bundle)
  job = send_ul_section(ctx, cur_sym, 3, 4, ext11, len);
  assert(get_bf_weights(ctx, &job.bfw, 0, &beam_id, w) == 6 && beam_id == 100);
  assert(get_bf_weights(ctx, &job.bfw, 1, &beam_id, w) == 2 && beam_id == 7 && weights_equal(w, w1, 2));

  // 6 weights for beam 7 replace its 2
  len = build_ext11(ext11, false, false, 4, 1, 6);
  set_ext11_beams(ext11, 1, 6, 7);
  job = send_ul_section(ctx, cur_sym, 3, 4, ext11, len);
  assert(get_bf_weights(ctx, &job.bfw, 0, &beam_id, w) == 6 && beam_id == 7);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.bfw_updates == 4 && stats.cplane_err_sect_ext11 == 0);

  // 4 weights is no configured count: the ext11 doesn't decode, and the section uses its beamId
  len = build_ext11(ext11, false, false, 2, 2, 4);
  job = send_ul_section(ctx, cur_sym, 7, 4, ext11, len);
  get_packet_processor_stats(ctx, &stats);
  assert(stats.cplane_err_sect_ext11 == 1 && stats.bfw_updates == 4);
  assert(job.bfw.num_bundles == 1 && get_bf_weights(ctx, &job.bfw, 0, &beam_id, w) == 6 && beam_id == 7);

  cleanup_packet_processor(ctx);
  printf("Beamforming weight counts passed!\n");
}

// Section Type 3: ext1/ext11 weights are stored as for Type 1 and each PRACH job carries its own set, read by symbol with
// get_prach_bfw_set() and get_bf_weights()
void test_prach_bf_weights(void)
{
  printf("Testing PRACH dynamic beamforming weights...\n");
  void *ctx = init_prach_test_ctx();
  set_num_bf_weights(ctx, 2);
  const int num_symbols_per_frame = 10 * 2 * 14;
  const int slot_in_frame = (1035 % num_symbols_per_frame) / 14;
  const int symbol = 1035 % 14;
  // Each case uses the same slot of a later frame, which releases the previous case's jobs
  uint64_t target_sym = 1035;
  oru_packet_processor_stats_t stats;
  oru_bfw_set_t set;
  uint16_t beam_id;
  c16_t w[2];

  // ext1: one bundle covering the section's 20 PRBs from PRB 3, with beam 5's new weights
  const c16_t w1[2] = {{1000, -1000}, {-2000, 2000}};
  uint8_t ext1[12];
  size_t ext1_len = build_ext1_2w(ext1, w1);
  const test_section3_t with_ext1 = {1, 5, ext1, ext1_len, false, 3};
  send_prach_cplane(ctx, target_sym, 1, &with_ext1, 1);
  assert(get_prach_bfw_set(ctx, slot_in_frame, 0, symbol, &set) == 5);
  assert(set.num_bundles == 1 && set.bundle_prbs == 20 && set.first_prb == 3);
  assert(get_bf_weights(ctx, &set, 0, &beam_id, w) == 2 && beam_id == 5 && weights_equal(w, w1, 2));
  // No C-Plane for this stream, or for a symbol before the section
  assert(get_prach_bfw_set(ctx, slot_in_frame, 1, symbol, &set) == -1);
  assert(get_prach_bfw_set(ctx, slot_in_frame, 0, symbol - 1, &set) == -1);

  // Two TDM occasions (symbols 5-8 and 9-12), without extensions: beam 5 gets the weights stored above, beam 9 has none
  // (static codebook)
  const test_section3_t occasion_a = {2, 5}, occasion_b = {3, 9};
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  send_prach_cplane(ctx, target_sym - symbol + 5, 1, &occasion_a, 1);
  send_prach_cplane(ctx, target_sym - symbol + 9, 1, &occasion_b, 1);
  assert(get_prach_bfw_set(ctx, slot_in_frame, 0, 5, &set) == 5);
  assert(set.num_bundles == 1 && set.bundle_prbs == 20 && set.first_prb == 0);
  assert(get_bf_weights(ctx, &set, 0, &beam_id, w) == 2 && beam_id == 5 && weights_equal(w, w1, 2));
  assert(get_prach_bfw_set(ctx, slot_in_frame, 0, 9, &set) == 9);
  assert(set.num_bundles == 0);

  // ext11 with weights: 10 bundles of 2 PRBs from PRB 4, beamIds 100 + b; the section beamId 6 is ignored
  uint8_t ext[EXT11_TEST_BUF_SIZE];
  test_section3_t with_ext11 = {4, 6, ext, build_ext11(ext, false, false, 2, 10, 2), false, 4};
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  send_prach_cplane(ctx, target_sym, 1, &with_ext11, 1);
  assert(get_prach_bfw_set(ctx, slot_in_frame, 0, symbol, &set) == 6);
  assert(set.num_bundles == 10 && set.bundle_prbs == 2 && set.first_prb == 4);
  assert(oru_bfw_bundle(&set, 23) == 9);
  for (int b = 0; b < 10; b++) {
    assert(get_bf_weights(ctx, &set, b, &beam_id, w) == 2 && beam_id == 100 + b);
    assert(weights_equal(w, (c16_t[]){ext11_weight(b, 0), ext11_weight(b, 1)}, 2));
  }

  // ext11 with disableBFWs and bundleOffset 1: 6 bundles of 4 PRBs from PRB 3, using the weights just stored for beamIds
  // 100-104, and none for beamId 200 of the last bundle
  with_ext11.ext_len = build_ext11(ext, false, true, 4, 6, 0);
  ext[3] |= 1;
  ext[16] = 200; // last bundle's beamId (5-byte header, then 2 bytes per bundle)
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  send_prach_cplane(ctx, target_sym, 1, &with_ext11, 1);
  assert(get_prach_bfw_set(ctx, slot_in_frame, 0, symbol, &set) == 6);
  assert(set.num_bundles == 6 && set.bundle_prbs == 4 && set.first_prb == 3);
  for (int b = 0; b < 5; b++) {
    assert(get_bf_weights(ctx, &set, b, &beam_id, w) == 2 && beam_id == 100 + b);
    assert(weights_equal(w, (c16_t[]){ext11_weight(b, 0), ext11_weight(b, 1)}, 2));
  }
  assert(get_bf_weights(ctx, &set, 5, &beam_id, w) == 0 && beam_id == 200);

  // A malformed ext11 (extLen past the end of the packet) on beam 5: the section gets beam 5's stored weights
  with_ext11.ext_len = build_ext11(ext, false, false, 2, 10, 2);
  ext[1] = 1;
  with_ext11.beam_id = 5;
  target_sym += num_symbols_per_frame;
  handle_absolute_symbol_tick(ctx, target_sym - 5); // beam lookups resolve the symbol nearest to now
  send_prach_cplane(ctx, target_sym, 1, &with_ext11, 1);
  assert(get_prach_bfw_set(ctx, slot_in_frame, 0, symbol, &set) == 5);
  assert(set.num_bundles == 1 && get_bf_weights(ctx, &set, 0, &beam_id, w) == 2 && weights_equal(w, w1, 2));

  get_packet_processor_stats(ctx, &stats);
  assert(stats.bfw_updates == 11 && stats.cplane_err_sect_ext11 == 1 && stats.bfw_stale == 0);
  cleanup_packet_processor(ctx);
  printf("PRACH dynamic beamforming weights passed!\n");
}

int main(int argc, char **argv)
{
  setup_dpdk(argc, argv);
  test_uplink_prb_offset();
  usleep(10000); // Delay is needed to let dpdk cleanup internal structures between cleanup/init calls
  test_init_cleanup();
  usleep(10000);
  test_cplane_timing_errors();
  usleep(10000);
  test_cplane_section_extension_1();
  usleep(10000);
  test_cplane_section_extension_11();
  usleep(10000);
  test_cplane_section_extension_11_buffer_size();
  usleep(10000);
  test_cplane_section_extension_other();
  usleep(10000);
  test_dl_dynamic_bf_weights();
  usleep(10000);
  test_bf_weight_cache();
  test_bf_weight_counts();
  usleep(10000);
  test_dl_multi_section_message();
  usleep(10000);
  test_ul_multi_section_message();
  usleep(10000);
  test_multi_section_timing_counted_once();
  usleep(10000);
  test_multi_section_extensions_and_truncation();
  usleep(10000);
  test_section_id_repeated();
  test_section_sym_inc();
  usleep(10000);
  test_cplane_uplane_match();

  test_uplane_prb_range_rejected();
  usleep(10000);
  test_uplane_short_payload_rejected();
  usleep(10000);

  test_dl_multi_section_same_beam();
  usleep(10000);
  test_frame_wrap_around();
  usleep(10000);
  test_cplane_14_symbols();
  usleep(10000);
  test_other_bw_16ant_prb_offset();
  usleep(10000);
  test_dl_wideband_fragments_4ant();
  usleep(10000);

  test_uplink_basic();
  usleep(10000);
  test_uplink_fragmentation();
  usleep(10000);
  test_uplink_large_mtu();
  usleep(10000);
  test_ul_eaxc_du_port();
  test_eaxc_ru_port_lists();
  test_eaxc_lists();
  test_ul_static_compression();
  test_ul_unsupported_comp_meth();
  test_prach_generation(4, false);
  const int offsets[] = {0, 1, 4, 15};
  for (unsigned i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
    usleep(10000);
    test_prach_generation(offsets[i], true);
  }
  usleep(10000);
  test_prach_occasions();
  usleep(10000);
  test_prach_multi_section_message();
  usleep(10000);
  test_prach_section_extensions();
  usleep(10000);
  test_prach_bf_weights();
  usleep(10000);
  test_hyper_frame_calculation();
  usleep(10000);
  test_dl_bfp_decompression(false);
  test_dl_bfp_decompression(true);
  usleep(10000);
  test_ul_bfp_compression();
  usleep(10000);
  test_large_delay_profile();
  usleep(10000);
  test_cplane_builders();
  usleep(10000);

  printf("All tests passed!\n");
  return 0;
}
