#!/bin/bash
# SPDX-License-Identifier: MIT

set -euo pipefail

if [[ $# -ne 2 ]]; then
    echo "Usage: $0 <gnb-telnet-address> <min-co-scheduling-events>" >&2
    exit 1
fi

GNB_TELNET="$1"
MIN_EVENTS="$2"

# Per-UE count of UL MU-MIMO co-scheduling events, from the gNB telnet server
# (ci get_ul_mu_mimo_cosched): one line "UE <rnti> ul_mu_mimo_cosched <count>"
# per connected UE. An event counts for both UEs of the pair, so the largest
# per-UE count is the number of events.
OUT=$(echo "ci get_ul_mu_mimo_cosched" | ncat "${GNB_TELNET}" 9090)
echo "${OUT}"
COUNT=$(awk '$3 == "ul_mu_mimo_cosched" && $4 > max { max = $4 } END { print max + 0 }' <<< "${OUT}")

echo "MU-MIMO co-scheduling events: ${COUNT} (minimum required: ${MIN_EVENTS})"
[[ "${COUNT}" -ge "${MIN_EVENTS}" ]]
