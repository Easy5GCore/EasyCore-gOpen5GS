/* SPDX-License-Identifier: AGPL-3.0-or-later */

#ifndef UPF_DATAPLANE_STATE_H
#define UPF_DATAPLANE_STATE_H

#include "ogs-gtp.h"
#include "ogs-pfcp.h"
#include "glbx-dataplane.h"

enum {
    UPF_DP_UPLINK = 0,
    UPF_DP_DOWNLINK,
    UPF_DP_DIRECTION_COUNT,
};

typedef struct upf_dp_session_s {
    uint64_t seid;
    uint64_t uplink_bps;
    uint64_t downlink_bps;
    uint32_t uplink_teid;
    uint32_t downlink_teid;
    uint8_t uplink_qfi;
    uint8_t downlink_qfi;

    uint8_t ipv4[OGS_IPV4_LEN];
    uint8_t ipv6[OGS_IPV6_LEN];
    uint8_t subnet4[OGS_IPV4_LEN];
    uint8_t mask4[OGS_IPV4_LEN];
    uint8_t subnet6[OGS_IPV6_LEN];
    uint8_t mask6[OGS_IPV6_LEN];
    /* Borrowed interfaces and socket outlive every published snapshot. */
    const ogs_pfcp_dev_t *dev4;
    const ogs_pfcp_dev_t *dev6;
    const ogs_sock_t *n3;
    ogs_sockaddr_t peer;

    uint8_t urr_count[UPF_DP_DIRECTION_COUNT];
    ogs_pfcp_urr_id_t urr_ids[UPF_DP_DIRECTION_COUNT][OGS_MAX_NUM_OF_URR];
} upf_dp_session_t;

typedef struct upf_dp_state_s {
    size_t count;
    const upf_dp_session_t *sessions;

    /* Built, published and retired by the control owner. Readers only look up. */
    glbx_dp_index_t teid_index;
    glbx_dp_index_t ipv4_index;
    glbx_dp_index_t ipv6_index;
} upf_dp_state_t;

upf_dp_state_t *upf_dp_state_build(void);
void upf_dp_state_free(upf_dp_state_t *state);
const upf_dp_session_t *upf_dp_lookup_teid(const upf_dp_state_t *state,
        uint32_t teid);
const upf_dp_session_t *upf_dp_lookup_ip(const upf_dp_state_t *state,
        int family, const uint8_t *address);

#endif
