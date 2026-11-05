/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#ifndef __OAIORAN_RU_H__
#define __OAIORAN_RU_H__

#include "oru_io.h"
#include <stdint.h>
#include "fh_compression.h"
#include "oru_packet_processor.h"

typedef struct {
  char *dpdk_devices[MAX_RU_PORTS];
  int num_dpdk_devices;
  char **extra_eal_args;
  int num_extra_eal_args;
} oru_fh_dpdk_config_t;

typedef struct {
  uint32_t num_ul_slots;
  uint32_t num_dl_slots;
  uint32_t num_ul_symbols;
  uint32_t num_dl_symbols;
  uint32_t tdd_pattern_length_slots;
} oru_fh_tdd_pattern_t;

typedef struct {
  fh_comp_method_t comp_type;
  int numerology;
  uint16_t num_prbs;
  // MTU configuration
  uint16_t mtu;
  // DU mac addreses, used to prepare Ethernet headers
  char *du_mac_addrs[MAX_RU_PORTS];
  int num_du_mac_addrs;
  // DPDK configuration
  oru_fh_dpdk_config_t dpdk_conf;
  // The main core for RX processing
  int rx_core;
  uint32_t T2a_up_min_uS;
  uint32_t T2a_up_max_uS;
  uint32_t T2a_cp_min_uS;
  uint32_t T2a_cp_max_uS;
  /* CLOCK_REALTIME timescale: FH_CLOCK_UTC (default) or FH_CLOCK_TAI. */
  fh_clock_timebase_t clock_timebase;
  oru_fh_tdd_pattern_t tdd_pattern;
  oru_eaxc_lists_t eaxc_lists; // the configured lists, or oru_eaxc_ru_port_lists(prach_eaxc_offset)
  int prach_kbar;
} oru_fh_config_t;

/**
 * @brief Initialize the O-RU Fronthaul interface.
 *
 * @param cfg Pointer to the fronthaul configuration structure.
 * @return void* Pointer to the initialized fronthaul handle, or NULL on failure.
 */
void *oru_fh_init(oru_fh_config_t *cfg);

/**
 * @brief Clean up and release resources used by the O-RU Fronthaul interface.
 *
 * @param handle Pointer to the fronthaul handle.
 */
void oru_fh_cleanup(void *handle);

/**
 * @brief Get the number of DL jobs ready to be processed.
 *
 * @param handle Pointer to the fronthaul handle.
 * @return int Number of ready jobs.
 */
int oru_fh_get_ready_jobs(void *handle);

/**
 * @brief Read downlink symbol data from the Fronthaul interface as raw, unassembled IQ streams.
 *
 * Each returned stream is one continuous, decompressed PRB run - see dl_iq_stream_t in
 * oru_packet_processor.h for the full contract. Placing/summing them into the final per-antenna
 * buffer is the caller's job, not this function's.
 *
 * @param handle Pointer to the fronthaul handle.
 * @param streams Caller-owned array, at least max_streams entries.
 * @param iq_arena Caller-owned scratch, at least DL_IQ_ARENA_PRBS(num_prb) * NR_NB_SC_PER_RB
 *                 uint32_t (num_prb as configured for this fronthaul instance).
 * @param max_streams Capacity of `streams` (pass MAX_DL_FRAGMENTS_PER_SYMBOL).
 * @param hyper_frame Absolute GPS hyper-frame number
 * @param frame Pointer to store the frame number of the read symbol.
 * @param slot Pointer to store the slot number of the read symbol.
 * @param symbol Pointer to store the symbol number.
 * @return Number of streams filled in (0..max_streams; 0 is a normal "nothing scheduled" outcome,
 *         not an error), or -1 on failure (invalid handle).
 */
int oru_fh_tx_read_symbol(void *handle,
                          dl_iq_stream_t *streams,
                          uint32_t *iq_arena,
                          int max_streams,
                          uint64_t *hyper_frame,
                          int *frame,
                          int *slot,
                          int *symbol);

/**
 * @brief Get the UTC anchor point mapping between 5G time and system time.
 *
 * @param handle Pointer to the fronthaul handle.
 * @param frame Pointer to store the reference frame number.
 * @param hyper_frame Pointer to store the reference hyperframe number (1024 frames each)
 * @param slot Pointer to store the reference slot number.
 * @param ts Pointer to a timespec structure to store the corresponding system time.
 * @return 0 on success, negative on error.
 */
int oru_fh_get_utc_anchor_point(void *handle, uint64_t *hyper_frame, uint32_t* frame, uint32_t* slot, struct timespec *ts);

/**
 * @brief Absolute symbol number (since the GPS epoch) in the numbering of oru_fh_get_utc_anchor_point().
 */
uint64_t oru_fh_absolute_symbol(void *handle, uint64_t hyper_frame, uint32_t frame, uint32_t slot, uint32_t symbol);

/**
 * @brief Sleep until the fronthaul clock has passed the end of an absolute symbol. Returns at once if it already has.
 */
void oru_fh_wait_symbol_end(void *handle, uint64_t absolute_symbol);

/**
 * @brief Send PRACH symbol data (U-Plane) over the Fronthaul interface.
 *
 * @param handle Pointer to the fronthaul handle.
 * @param prachF Array of pointers to buffers containing the frequency-domain PRACH IQ samples.
 * @param nb_rx Number of RX antennas.
 * @param frame Target frame number.
 * @param slot Target slot number.
 * @param symbol Target symbol number.
 */
void oru_fh_rx_send_prach(void *handle, uint32_t **prachF, int nb_rx, int frame, int slot, int symbol);

/**
 * @brief Poll for pending UL jobs
 *
 * @param handle Pointer to the fronthaul handle.
 * @param job Job descriptor
 *
 * @returns 0 if successful, -1 otherwise
 */
int oru_fh_poll_ul_job(void *handle, ul_job_t *job);

/**
 * @brief Beam the DU declared for a PRACH stream (C-Plane section type 3 beamId).
 *
 * @param handle Pointer to the fronthaul handle.
 * @param slot Slot in frame.
 * @param stream PRACH stream (eAxC minus the PRACH eAxC offset).
 * @param symbol Symbol in slot, as passed to oru_fh_rx_send_prach().
 * @return The beam id, or -1 when no PRACH C-Plane section covers that slot, stream and symbol.
 */
int oru_fh_get_prach_beam_id(void *handle, int slot, int stream, int symbol);

/**
 * @brief Get the DL-direction symbol bitmask for the configured TDD pattern.
 *
 * @param handle Pointer to the fronthaul handle.
 * @param bitmask Pointer to store the (read-only, internally owned) bitmask buffer.
 * @param bit_length Pointer to store the bitmask length in bits (one repeating TDD period).
 */
void oru_fh_get_dl_symbol_bitmask(void *handle, const uint8_t **bitmask, uint16_t *bit_length);

/**
 * @brief Send PUSCH symbol data (U-Plane) over the Fronthaul interface.
 *
 * @param handle Pointer to the fronthaul handle.
 * @param puschF Array of pointers to buffers containing the frequency-domain PUSCH IQ samples.
 * @param symbol Absolute symbol index within slot (0–13); must be within the job's symbol range
 * @param job Job descriptor
 */
void oru_fh_rx_send_pusch(void *handle, uint32_t *puschF, int symbol, const ul_job_t *job);

/**
 * @brief Start the O-RU Fronthaul processing threads and loops.
 *
 * @param handle Pointer to the fronthaul handle.
 * @return int 0 on success, negative on error.
 */
int oru_fh_start(void *handle);

/**
 * @brief Stop the O-RU Fronthaul processing.
 *
 * @param handle Pointer to the fronthaul handle.
 */
void oru_fh_stop(void *handle);
void oru_fh_print_stats(void *handle);
#endif
