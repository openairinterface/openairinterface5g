/*
 * SPDX-License-Identifier: LicenseRef-CSSL-1.0
 */

#include "nfapi/oai_integration/vendor_ext.h"
#include "nfapi/open-nFAPI/nfapi/public_inc/nfapi_nr_interface_scf.h"
#include "openair2/NR_PHY_INTERFACE/NR_IF_Module.h"
#include "openair2/NR_UE_PHY_INTERFACE/NR_IF_Module.h"
#include "openair1/PHY/defs_nr_UE.h"
#include "position_interface.h"

// Define signal handler to attempt graceful termination
bool stop = false;

void sigint_handler(int arg)
{
  static const char msg[] = "\nCaught SIGINT, shutting down\nPress again CTRL+C to force shutdown\n";
  __attribute__((unused)) int unused = write(STDOUT_FILENO, msg, sizeof(msg) - 1);
  UNUSED(arg);
  stop = true;
}

int oai_nfapi_nr_crc_indication(nfapi_nr_crc_indication_t *ind)
{
  UNUSED(ind);
  return (0);
}
int oai_nfapi_nr_srs_indication(nfapi_nr_srs_indication_t *ind)
{
  UNUSED(ind);
  return (0);
}
int oai_nfapi_nr_srs_toa_vendor_ext_indication(nfapi_nr_srs_toa_vendor_ext_indication_t *ind)
{
  UNUSED(ind);
  return (0);
}
int oai_nfapi_nr_uci_indication(nfapi_nr_uci_indication_t *ind)
{
  UNUSED(ind);
  return (0);
}
int oai_nfapi_nr_rach_indication(nfapi_nr_rach_indication_t *ind)
{
  UNUSED(ind);
  return (0);
}
int oai_nfapi_nr_rx_data_indication(nfapi_nr_rx_data_indication_t *ind)
{
  UNUSED(ind);
  return 0;
}

void handle_nr_slot_ind(uint16_t sfn, uint16_t slot)
{
  UNUSED(sfn);
  UNUSED(slot);
}

void configure_nr_nfapi_pnf(char *vnf_ip_addr, int vnf_p5_port, char *pnf_ip_addr, int pnf_p7_port, int vnf_p7_port)
{
  UNUSED(vnf_ip_addr);
  UNUSED(vnf_p5_port);
  UNUSED(pnf_ip_addr);
  UNUSED(pnf_p7_port);
  UNUSED(vnf_p7_port);
}
void configure_nr_nfapi_vnf(eth_params_t params)
{
  UNUSED(params);
}

void trs_freq_correction(PHY_VARS_NR_UE *ue, int cfo)
{
}

#ifdef E2_AGENT
#include "openair2/E2AP/RAN_FUNCTION/O-RAN/ran_func_rc_extern.h"

// L2_NR calls the E2SM-RC under E2_AGENT, but the E2 RAN functions
// are not linked into simulators.
void signal_rrc_msg(const nr_rrc_class_e nr_channel, const uint32_t rrc_msg_id, const byte_array_t rrc_ba)
{
  AssertFatal(false, "`signal_rrc_msg` called in a simulator\n");
}

void signal_ue_id(const gNB_RRC_UE_t *rrc_ue_context, const uint16_t class, const uint32_t msg_id)
{
  AssertFatal(false, "`signal_ue_id` called in a simulator\n");
}

void signal_rrc_state_changed_to(const gNB_RRC_UE_t *rrc_ue_context, const rrc_state_e2sm_rc_e rrc_state)
{
  AssertFatal(false, "`signal_rrc_state_changed_to` called in a simulator\n");
}
#endif
