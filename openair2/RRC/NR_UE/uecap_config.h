/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#ifndef NR_UE_UECAP_CONFIG_H
#define NR_UE_UECAP_CONFIG_H

/*
 * Per-UE-instance section of the UE configuration file, used to modify the UE capability container
 * (loaded from the uecap_file, or generated if absent). Section name: "uecap<instance>"
 */

#define UECAP_CONFIG_SECTION_PREFIX "uecap"

#define UECAP_CONFIG_STRING_RELEASE "release"
#define UECAP_HELP_STRING_RELEASE "3GPP release advertised in the UE capabilities\n"

typedef struct nr_uecap_config_s {
  int release;
} nr_uecap_config_t;

// clang-format off
/*------------------------------------------------------------------------------------------------------------------------------*/
/*   optname                         helpstr                      paramflags  XXXptr                   defXXXval     type    numelt */
/*------------------------------------------------------------------------------------------------------------------------------*/
#define UECAP_CONFIG_PARAMS_DEF(cfg) { \
  {UECAP_CONFIG_STRING_RELEASE,      UECAP_HELP_STRING_RELEASE,   0,          .iptr = &(cfg)->release, .defintval = 15, TYPE_INT, 0}, \
}
// clang-format on

void nr_rrc_ue_read_uecap_config(int instance, nr_uecap_config_t *cfg);

#endif
