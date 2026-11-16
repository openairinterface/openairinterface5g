/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include "nr_srs_aoa.h"
#include <math.h>
#include <stdbool.h>

double nr_srs_estimate_aoa(const nfapi_nr_srs_normalized_channel_iq_matrix_t *m)
{
  const uint16_t Ng = m->num_gnb_antenna_elements; // aperture
  const uint16_t Nu = m->num_ue_srs_ports;
  const uint16_t Np = m->num_prgs;
  if (Ng < 2 || Nu == 0 || Np == 0)
    return NAN; // no aperture -> AoA undefined

  int64_t re = 0, im = 0;
  const bool is16 = (m->normalized_iq_representation != 0); // 0: c8_t, 1: c16_t
  const c16_t *ch16 = (const c16_t *)m->channel_matrix;
  const c8_t *ch8 = (const c8_t *)m->channel_matrix;
  for (int uI = 0; uI < Nu; uI++) {
    for (int gI = 0; gI + 1 < Ng; gI++) { // adjacent antenna pairs (extends to >2 antennas)
      const int base_g = uI * Ng * Np + gI * Np;
      const int base_g1 = uI * Ng * Np + (gI + 1) * Np;
      for (int pI = 0; pI < Np; pI++) {
        int xr, xi, yr, yi;
        if (is16) {
          xr = ch16[base_g + pI].r;
          xi = ch16[base_g + pI].i;
          yr = ch16[base_g1 + pI].r;
          yi = ch16[base_g1 + pI].i;
        } else {
          xr = ch8[base_g + pI].r;
          xi = ch8[base_g + pI].i;
          yr = ch8[base_g1 + pI].r;
          yi = ch8[base_g1 + pI].i;
        }
        re += (int64_t)xr * yr + (int64_t)xi * yi; // Re{conj(x)*y}
        im += (int64_t)xr * yi - (int64_t)xi * yr; // Im{conj(x)*y}
      }
    }
  }
  if (re == 0 && im == 0)
    return NAN; // no signal / passthrough with no cross-antenna phase

  double s = atan2((double)im, (double)re) / M_PI; // = sin(theta) for d = lambda/2
  if (s > 1.0)
    s = 1.0;
  if (s < -1.0)
    s = -1.0;
  return asin(s) * 180.0 / M_PI; // [-90, 90]
}

double nr_srs_aoa_to_absolute(double raw_deg, double beam_deg)
{
  double s = sin(raw_deg * M_PI / 180.0) + sin(beam_deg * M_PI / 180.0);
  s -= 2.0 * floor((s + 1.0) / 2.0); // wrap to [-1, 1)
  return asin(s) * 180.0 / M_PI;
}

int nr_srs_aoa_beam_pos(int beam_idx, const int16_t *ssb_beam, int ssb_len, int num_beams)
{
  for (int i = 0, pos = 0; i < ssb_len && pos < num_beams; i++) {
    if (ssb_beam[i] < 0)
      continue;
    if (ssb_beam[i] == beam_idx)
      return pos;
    pos++;
  }
  return -1;
}

int nr_srs_aoa_select_beam(double aoa_deg, const double *angles, int num_beams, int cur, double margin_deg)
{
  int best = cur;
  for (int b = 0; b < num_beams; b++)
    if (fabs(aoa_deg - angles[b]) < fabs(aoa_deg - angles[best]))
      best = b;
  if (best == cur || fabs(aoa_deg - angles[cur]) - fabs(aoa_deg - angles[best]) < margin_deg)
    return -1;
  return best;
}

int nr_srs_aoa_beam_at(int pos, const int16_t *ssb_beam, int ssb_len)
{
  for (int i = 0; i < ssb_len; i++)
    if (ssb_beam[i] >= 0 && pos-- == 0)
      return ssb_beam[i];
  return -1;
}
