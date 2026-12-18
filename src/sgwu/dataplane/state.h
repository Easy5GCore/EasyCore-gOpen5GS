/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef SGWU_DATAPLANE_STATE_H
#define SGWU_DATAPLANE_STATE_H

#include "ogs-gtp.h"
#include "ogs-pfcp.h"

enum {
    SGWU_DP_UPLINK = 0,     /* S1-U to S5/S8-U */
    SGWU_DP_DOWNLINK,       /* S5/S8-U to S1-U */
    SGWU_DP_DIRECTION_COUNT,
};

/* A G-PDU received with the local TEID leaves with the remote TEID for the
 * peer, as the PDR's forwarding FAR sends it on the reference path. */
typedef struct sgwu_dp_tunnel_s {
    uint32_t teid;
    uint32_t remote_teid;
    unsigned int direction;
    ogs_sockaddr_t peer;
} sgwu_dp_tunnel_t;

typedef struct sgwu_dp_state_s {
    size_t count;
    const sgwu_dp_tunnel_t *tunnels;

    /* Built, published and retired by the control owner. Readers only look up. */
    size_t index_capacity;
    size_t *teid_index;
} sgwu_dp_state_t;

/* Compile every established relay that the given GTP-U socket sends. */
sgwu_dp_state_t *sgwu_dp_state_build(const ogs_sock_t *sock);
void sgwu_dp_state_free(sgwu_dp_state_t *state);
const sgwu_dp_tunnel_t *sgwu_dp_lookup_teid(const sgwu_dp_state_t *state,
        uint32_t teid);

#endif
