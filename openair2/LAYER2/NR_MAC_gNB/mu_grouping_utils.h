/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#ifndef MU_GROUPING_UTILS_H
#define MU_GROUPING_UTILS_H

#include "LAYER2/NR_MAC_gNB/nr_mac_gNB.h"

void nr_srs_channel_update(nr_srs_channel_t *ch,
                           const c16_t *channel_matrix,
                           int nu,
                           int ng,
                           int nprg,
                           int ul_ri,
                           long transform_precoding,
                           uint8_t tpmi,
                           frame_t frame,
                           slot_t slot);
void nr_srs_channel_free(nr_srs_channel_t *ch);
float nr_srs_pair_correlation(const nr_srs_channel_t *a, const nr_srs_channel_t *b, int dir);

#endif // MU_GROUPING_UTILS_H
