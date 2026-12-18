/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

/*
 * Pure-math helper: phase-slope azimuth AoA estimation from the SRS per-antenna
 * channel (SCF 222.10.04 nfapi_nr_srs_normalized_channel_iq_matrix_t). nr_srs_aoa.c is
 * self-contained (no MAC/RRC/logging dependencies) on purpose, so the exact
 * algorithm used by the live path (gNB_scheduler_srs.c / handle_nr_srs_measurements)
 * is directly unit-testable with synthetic channel matrices at known angles -
 * see openair2/LAYER2/NR_MAC_gNB/tests/test_nr_srs_aoa.c.
 */

#ifndef NR_SRS_AOA_H
#define NR_SRS_AOA_H

#include <stdint.h>
#include "common/platform_types.h"
#include "nfapi/open-nFAPI/nfapi/public_inc/nfapi_nr_interface_scf.h"

/* Phase-slope azimuth AoA (deg) from the SRS per-antenna channel.
 *
 * The gNB receives SRS on its own antenna array (aperture = num_gnb_antenna_elements), so this
 * estimates the uplink AoA directly at the node that selects the beam - no UE->gNB angle plumbing,
 * no non-standard UCI (SRS gNB-side). By reciprocity UL AoA ~= DL AoD, i.e. the direction to steer
 * the O-RU beam.
 *
 * For a half-wavelength ULA a plane wave at angle theta gives a constant phase step Delta_phi =
 * pi*sin(theta) between adjacent antennas, so theta = asin(Delta_phi/pi). Delta_phi is recovered
 * from the complex cross-correlation of adjacent antennas conj(H[g])*H[g+1], accumulated coherently
 * over all UE SRS ports and PRGs (and adjacent-antenna pairs), taking a single atan2 at the end
 * (never average raw angles - that is noise-fragile and wraps at +-pi).
 *
 * Channel matrix layout (SCF 222.10.04): array[uI*Ng*Np + gI*Np + pI], uI=UE SRS port,
 * gI=gNB antenna, pI=PRG. We correlate adjacent gI for each (uI, pI).
 *
 * Returns azimuth in [-90,90] deg, or NAN if no aperture (Ng<2) / no signal. LOS-only physics:
 * in multipath the slope reflects a power-weighted dominant direction, not a clean geometric angle. */
double nr_srs_estimate_aoa(const nfapi_nr_srs_normalized_channel_iq_matrix_t *m);

/* Convert a raw nr_srs_estimate_aoa() result into the array-boresight frame, given the pointing
 * angle beam_deg of the beam whose weights the O-RU applied to the UL samples.
 *
 * The O-RU combines UL with the codebook weight w itself (combine_ul_beam_fd()). The codebook steers
 * beam_deg with w[n] = exp(-j*n*pi*sin(beam_deg)), so w subtracts pi*sin(beam_deg) from the
 * per-antenna phase step the estimator measures: sin(raw) = sin(theta) - sin(beam_deg), modulo 2
 * because the phase step itself wraps at +-pi. Undo it in that same sine/phase domain, with the
 * same wrap. Adding degrees is only approximate, and breaks once the difference leaves [-1, 1)
 * (e.g. theta -30 deg on a 45 deg beam reads raw 52.5 deg). */
double nr_srs_aoa_to_absolute(double raw_deg, double beam_deg);

/* aoa_beam_angles and the uniform AoA sectors are indexed by beam position: the order of the
 * transmitted SSBs. UE_beam_index holds the FAPI beam index (the beam ID ssb_beams[pos] with
 * bf_method predefined), so convert with ssb_beam = beam_index_list (SSB index -> FAPI beam index, -1 for
 * SSBs not transmitted, filled by fill_beam_index_list()) over the num_beams transmitted SSBs. */
int nr_srs_aoa_beam_pos(int beam_idx, const int16_t *ssb_beam, int ssb_len, int num_beams);

/* Select the beam position whose pointing angle is nearest to aoa_deg (array-boresight frame).
 * Hysteresis: keep cur unless the new beam is margin_deg closer than cur. Returns -1 to keep cur. */
int nr_srs_aoa_select_beam(double aoa_deg, const double *angles, int num_beams, int cur, double margin_deg);

int nr_srs_aoa_beam_at(int pos, const int16_t *ssb_beam, int ssb_len);

#endif /* NR_SRS_AOA_H */
