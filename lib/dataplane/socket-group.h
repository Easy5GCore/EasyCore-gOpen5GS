/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef GLBX_DATAPLANE_SOCKET_GROUP_H
#define GLBX_DATAPLANE_SOCKET_GROUP_H

#include "pool.h"

/* Where a G-PDU goes when its inner packet is not an unfragmented IPv4 or
 * IPv6 TCP/UDP datagram that fits the GTP-U length. */
typedef enum {
    /* The control socket, for a receiver that inspects the inner packet. */
    GLBX_DP_INNER_CONTROL = 0,
    /* The worker the TEID alone selects, for a relay that does not. */
    GLBX_DP_INNER_TEID,
} glbx_dp_inner_fallback_e;

/* One control socket plus worker_count receive sockets on the same GTP-U
 * endpoint. A classic BPF reuseport program hashes the TEID and the inner
 * IPv4 or IPv6 TCP/UDP tuple, so each flow stays on one worker socket while
 * the group is unchanged. Path management, G-PDUs with TEID 0, truncated or
 * malformed GTP-U headers and, by default, fragments, other protocols and
 * malformed inner packets reach the control socket. The caller owns
 * worker_socks and removes their poll registrations or joins their workers
 * before closing them. The caller's node owns node->sock. The label names
 * the group in logs, such as "UPF N3". */
int glbx_dp_socket_group_open(ogs_socknode_t *node, unsigned int worker_count,
        ogs_sock_t *worker_socks[], glbx_dp_inner_fallback_e fallback,
        const char *label);
void glbx_dp_socket_group_close(ogs_sock_t *worker_socks[],
        unsigned int worker_count);

#endif
